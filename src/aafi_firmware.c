/* aafi_firmware.c — RP2040 glitch firmware.
 *
 * The firmware is deliberately small and dependency-free: no SDK, no
 * printf, no libc string parsing. It loads the assembled glitch
 * program into PIO0 SM0, arms it with (delay, width) over UART, and
 * reports the trigger-to-done timing from the free-running 1 MHz
 * timer. Register writes are the only hardware access, through the
 * HAL — which is why the identical source runs under the host test
 * harness with simulated registers.
 *
 * Clock note: the firmware does NOT reconfigure the PLL. It uses the
 * clock the boot stage configured (125 MHz on a stock Pico) and
 * reports it in the banner, so the host can convert PIO cycles to
 * nanoseconds. If the boot stage configures a different clock, the
 * cycle counts stay correct and only the ns conversion changes.
 */
#include "aafi_firmware.h"
#include "aafi_hal.h"
#include "aafi_pio_program.h"

#include <stddef.h>

/* ---- UART output (polling, no interrupts) ---- */

static void aafi_uart_putc(aafi_fw_t *fw, char c)
{
    (void)fw;
    while ((aafi_hw_read(AAFI_UART0_BASE + AAFI_UART_FR_OFF) &
            AAFI_UART_FR_TXFF_BIT) != 0) {
        /* spin until the TX FIFO has room */
    }
    aafi_hw_write(AAFI_UART0_BASE + AAFI_UART_DR_OFF,
                  (uint32_t)(uint8_t)c);
}

static void aafi_uart_puts(aafi_fw_t *fw, const char *s)
{
    while (*s != '\0') {
        aafi_uart_putc(fw, *s);
        s++;
    }
}

static void aafi_uart_put_u64(aafi_fw_t *fw, uint64_t v)
{
    char buf[21];
    int i = 20;
    buf[20] = '\0';
    if (v == 0) {
        aafi_uart_putc(fw, '0');
        return;
    }
    while (v > 0) {
        i--;
        buf[i] = (char)('0' + (v % 10u));
        v /= 10u;
    }
    aafi_uart_puts(fw, buf + i);
}

static void aafi_uart_put_u32(aafi_fw_t *fw, uint32_t v)
{
    aafi_uart_put_u64(fw, (uint64_t)v);
}

/* ---- tiny decimal parser (no libc) ---- */

static int aafi_parse_u32(const char **p, uint32_t *out)
{
    const char *s = *p;
    uint32_t v = 0;
    int any = 0;
    while (*s == ' ' || *s == '\t') {
        s++;
    }
    while (*s >= '0' && *s <= '9') {
        uint32_t d = (uint32_t)(*s - '0');
        if (v > (0xFFFFFFFFu - d) / 10u) {
            return -1; /* overflow */
        }
        v = v * 10u + d;
        any = 1;
        s++;
    }
    if (!any) {
        return -1;
    }
    *out = v;
    *p = s;
    return 0;
}

static int aafi_starts_with(const char *s, const char *prefix)
{
    while (*prefix != '\0') {
        if (*s != *prefix) {
            return 0;
        }
        s++;
        prefix++;
    }
    return 1;
}

/* ---- timer ---- */

uint64_t aafi_fw_timestamp_us(void)
{
    uint32_t lo, hi;
    /* Reading TIMELW latches TIMEHW, so read low first. */
    lo = aafi_hw_read(AAFI_TIMER_BASE + AAFI_TIMER_TIMELW_OFF);
    hi = aafi_hw_read(AAFI_TIMER_BASE + AAFI_TIMER_TIMEHW_OFF);
    return ((uint64_t)hi << 32) | (uint64_t)lo;
}

/* ---- init ---- */

void aafi_fw_init(aafi_fw_t *fw, uint32_t sysclk_hz)
{
    uint32_t reset_bits = AAFI_RESETS_PIO0_BIT | AAFI_RESETS_UART0_BIT;
    uint32_t baud_div, ibrd, fbrd;
    int i;

    fw->sysclk_hz = sysclk_hz;
    fw->armed = 0;
    fw->done = 0;
    fw->arm_us = 0;
    fw->done_us = 0;
    fw->line_len = 0;
    fw->line[0] = '\0';

    /* Bring PIO0 and UART0 out of reset (atomic CLEAR alias at
     * RESETS + 0x2000), then wait for RESET_DONE. */
    aafi_hw_write(AAFI_RESETS_BASE + 0x2000u + AAFI_RESETS_RESET_OFF,
                  reset_bits);
    while ((aafi_hw_read(AAFI_RESETS_BASE + AAFI_RESETS_RESET_DONE_OFF) &
            reset_bits) != reset_bits) {
        /* spin until both peripherals report out of reset */
    }

    /* GPIO functions: GP0/GP1 to PIO0, GP16/GP17 to UART0. */
    aafi_hw_write(AAFI_IO_BANK0_BASE + AAFI_GPIO_CTRL_OFF(AAFI_PIN_TRIGGER),
                  AAFI_GPIO_FUNC_PIO0);
    aafi_hw_write(AAFI_IO_BANK0_BASE + AAFI_GPIO_CTRL_OFF(AAFI_PIN_CROWBAR),
                  AAFI_GPIO_FUNC_PIO0);
    aafi_hw_write(AAFI_IO_BANK0_BASE + AAFI_GPIO_CTRL_OFF(AAFI_PIN_UART_TX),
                  AAFI_GPIO_FUNC_UART);
    aafi_hw_write(AAFI_IO_BANK0_BASE + AAFI_GPIO_CTRL_OFF(AAFI_PIN_UART_RX),
                  AAFI_GPIO_FUNC_UART);

    /* Pads: trigger input enabled; crowbar output, 12 mA drive,
     * fast slew (the MOSFET gate wants a sharp edge). */
    aafi_hw_write(AAFI_PADS_BANK0_BASE + AAFI_PADS_GPIO_OFF(AAFI_PIN_TRIGGER),
                  AAFI_PADS_IE_BIT);
    aafi_hw_write(AAFI_PADS_BANK0_BASE + AAFI_PADS_GPIO_OFF(AAFI_PIN_CROWBAR),
                  (3u << AAFI_PADS_DRIVE_SHIFT) | AAFI_PADS_SLEWFAST_BIT);
    aafi_hw_write(AAFI_PADS_BANK0_BASE + AAFI_PADS_GPIO_OFF(AAFI_PIN_UART_RX),
                  AAFI_PADS_IE_BIT);

    /* UART0: 115200 8N1, FIFO enabled. Disable first, set the
     * divisor from the measured clock, then enable. */
    aafi_hw_write(AAFI_UART0_BASE + AAFI_UART_CR_OFF, 0);
    baud_div = sysclk_hz / (16u * AAFI_FW_UART_BAUD);
    ibrd = baud_div;
    fbrd = ((sysclk_hz % (16u * AAFI_FW_UART_BAUD)) * 64u +
            (16u * AAFI_FW_UART_BAUD) / 2u) /
           (16u * AAFI_FW_UART_BAUD);
    aafi_hw_write(AAFI_UART0_BASE + AAFI_UART_IBRD_OFF, ibrd);
    aafi_hw_write(AAFI_UART0_BASE + AAFI_UART_FBRD_OFF, fbrd);
    aafi_hw_write(AAFI_UART0_BASE + AAFI_UART_LCR_H_OFF,
                  AAFI_UART_LCR_8BIT_FIFO);
    aafi_hw_write(AAFI_UART0_BASE + AAFI_UART_CR_OFF, AAFI_UART_CR_ENABLE);

    /* Load the glitch program into PIO0 instruction memory. */
    for (i = 0; i < AAFI_PIO_PROGRAM_LEN; i++) {
        aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_INSTR_MEM_OFF +
                          (uint32_t)i * 4u,
                      (uint32_t)aafi_pio_program[i]);
    }
    /* SM0: clock divider 1.0 (full system clock); EXECCTRL and
     * SHIFTCTRL stay at reset (no side-set, no autopull, 32-bit
     * shifts) — the program needs none of them. PINCTRL: SET group
     * is 1 pin at GP1 (crowbar), IN base is GP0 (trigger). */
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_SM_CLKDIV_OFF(0),
                  1u << AAFI_PIO_CLKDIV_INT_SHIFT);
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_SM_EXECCTRL_OFF(0), 0);
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_SM_SHIFTCTRL_OFF(0), 0);
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_SM_PINCTRL_OFF(0),
                  (1u << AAFI_PIO_PINCTRL_SET_COUNT_SHIFT) |
                      ((uint32_t)AAFI_PIN_CROWBAR
                       << AAFI_PIO_PINCTRL_SET_BASE_SHIFT));
    /* Clear any stale done flag, then enable SM0. */
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_IRQ_OFF, 1u << 0);
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_CTRL_OFF,
                  AAFI_PIO_CTRL_SM_ENABLE(0));

    aafi_uart_puts(fw, "AAFI ");
    aafi_uart_puts(fw, AAFI_FW_VERSION);
    aafi_uart_puts(fw, " ready sysclk=");
    aafi_uart_put_u32(fw, sysclk_hz);
    aafi_uart_puts(fw, "\n");
}

/* ---- arm / poll / reset ---- */

int aafi_fw_arm(aafi_fw_t *fw, uint32_t delay, uint32_t width)
{
    uint32_t flevel;
    if (delay < 1 || delay > AAFI_FW_MAX_DELAY || width < 1 ||
        width > AAFI_FW_MAX_WIDTH) {
        return -1;
    }
    /* The TX FIFO must be empty: a non-empty FIFO means a previous
     * shot's parameters were never consumed, and writing now would
     * queue a shot with stale parameters. */
    flevel = aafi_hw_read(AAFI_PIO0_BASE + AAFI_PIO_FLEVEL_OFF);
    if ((flevel & 0xFu) != 0) {
        return -1;
    }
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_TXF0_OFF, delay);
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_TXF0_OFF, width);
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_IRQ_OFF, 1u << 0);
    fw->armed = 1;
    fw->done = 0;
    fw->arm_us = aafi_fw_timestamp_us();
    fw->done_us = 0;
    return 0;
}

int aafi_fw_poll(aafi_fw_t *fw)
{
    uint32_t irq = aafi_hw_read(AAFI_PIO0_BASE + AAFI_PIO_IRQ_OFF);
    if ((irq & (1u << 0)) == 0) {
        return 0;
    }
    fw->done = 1;
    fw->armed = 0;
    fw->done_us = aafi_fw_timestamp_us();
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_IRQ_OFF, 1u << 0);
    return 1;
}

void aafi_fw_reset(aafi_fw_t *fw)
{
    uint32_t ctrl;
    /* Restart SM0 (the RESTART bit is self-clearing) and re-enable. */
    ctrl = aafi_hw_read(AAFI_PIO0_BASE + AAFI_PIO_CTRL_OFF);
    ctrl |= AAFI_PIO_CTRL_SM_RESTART(0);
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_CTRL_OFF, ctrl);
    aafi_hw_write(AAFI_PIO0_BASE + AAFI_PIO_IRQ_OFF, 1u << 0);
    fw->armed = 0;
    fw->done = 0;
    fw->arm_us = 0;
    fw->done_us = 0;
}

/* ---- command protocol ---- */

void aafi_fw_command(aafi_fw_t *fw, const char *line)
{
    if (aafi_starts_with(line, "PING")) {
        aafi_uart_puts(fw, "PONG aafi ");
        aafi_uart_puts(fw, AAFI_FW_VERSION);
        aafi_uart_puts(fw, "\n");
        return;
    }
    if (aafi_starts_with(line, "ARM")) {
        const char *p = line + 3;
        uint32_t delay, width;
        if (aafi_parse_u32(&p, &delay) != 0 ||
            aafi_parse_u32(&p, &width) != 0) {
            aafi_uart_puts(fw, "ERR bad-arm\n");
            return;
        }
        if (aafi_fw_arm(fw, delay, width) != 0) {
            /* Distinguish a busy FIFO from bad parameters. */
            if (delay < 1 || delay > AAFI_FW_MAX_DELAY || width < 1 ||
                width > AAFI_FW_MAX_WIDTH) {
                aafi_uart_puts(fw, "ERR bad-arm\n");
            } else {
                aafi_uart_puts(fw, "ERR busy\n");
            }
            return;
        }
        aafi_uart_puts(fw, "ARMED ");
        aafi_uart_put_u32(fw, delay);
        aafi_uart_putc(fw, ' ');
        aafi_uart_put_u32(fw, width);
        aafi_uart_puts(fw, "\n");
        return;
    }
    if (aafi_starts_with(line, "STATUS")) {
        uint64_t delta = 0;
        if (fw->done_us >= fw->arm_us) {
            delta = fw->done_us - fw->arm_us;
        }
        aafi_uart_puts(fw, "STATUS armed=");
        aafi_uart_put_u32(fw, (uint32_t)fw->armed);
        aafi_uart_puts(fw, " done=");
        aafi_uart_put_u32(fw, (uint32_t)fw->done);
        aafi_uart_puts(fw, " arm_us=");
        aafi_uart_put_u64(fw, fw->arm_us);
        aafi_uart_puts(fw, " done_us=");
        aafi_uart_put_u64(fw, fw->done_us);
        aafi_uart_puts(fw, " delta_us=");
        aafi_uart_put_u64(fw, delta);
        aafi_uart_puts(fw, "\n");
        return;
    }
    if (aafi_starts_with(line, "RESET")) {
        aafi_fw_reset(fw);
        aafi_uart_puts(fw, "RESET OK\n");
        return;
    }
    aafi_uart_puts(fw, "ERR unknown\n");
}

int aafi_fw_loop_once(aafi_fw_t *fw)
{
    uint32_t fr;
    uint32_t dr;
    char c;

    fr = aafi_hw_read(AAFI_UART0_BASE + AAFI_UART_FR_OFF);
    if ((fr & AAFI_UART_FR_RXFE_BIT) != 0) {
        return 0; /* nothing to read */
    }
    dr = aafi_hw_read(AAFI_UART0_BASE + AAFI_UART_DR_OFF);
    c = (char)(dr & 0xFFu);
    if (c == '\n' || c == '\r') {
        if (fw->line_len < 0) {
            /* A line that overflowed: report it once, then clear. */
            aafi_uart_puts(fw, "ERR line-too-long\n");
            fw->line_len = 0;
            fw->line[0] = '\0';
            return 1;
        }
        fw->line[fw->line_len] = '\0';
        aafi_fw_command(fw, fw->line);
        fw->line_len = 0;
        fw->line[0] = '\0';
        return 1;
    }
    if (fw->line_len < 0) {
        /* Already overflowed: discard until the newline. */
        return 0;
    }
    if (fw->line_len >= AAFI_FW_LINE_MAX - 1) {
        /* Overflow: mark the line discarded; the newline above
         * reports it. */
        fw->line_len = -1;
        return 0;
    }
    fw->line[fw->line_len] = c;
    fw->line_len++;
    return 0;
}

#ifndef AAFI_HOST_TEST
void aafi_fw_main(aafi_fw_t *fw)
{
    for (;;) {
        aafi_fw_poll(fw);
        aafi_fw_loop_once(fw);
    }
}

int main(void)
{
    static aafi_fw_t fw;
    aafi_fw_init(&fw, 125000000u);
    aafi_fw_main(&fw);
    return 0; /* unreachable */
}
#endif
