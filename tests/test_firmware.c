/* test_firmware.c — the glitch firmware against a stubbed RP2040
 * register map.
 *
 * The firmware accesses hardware only through the HAL, so this test
 * provides aafi_hw_read/write backed by a stub: a register array per
 * peripheral, a UART TX log / RX queue, a PIO TX-FIFO model, the
 * RESETS done handshake, and a free-running microsecond timer. The
 * exact same firmware source runs here and on the target.
 */
#define AAFI_HOST_TEST 1
#include "aafi_test.h"
#include "aafi_firmware.h"
#include "aafi_hal.h"
#include "aafi_pio_program.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- stub register state ---- */

static uint32_t stub_io_bank0[0x100];
static uint32_t stub_pads_bank0[0x100];
static uint32_t stub_uart0[0x40];
static uint32_t stub_pio0[0x100];

static uint32_t stub_reset = 0xFFFFFFFFu;
static uint32_t stub_reset_done = 0;
static uint32_t stub_irq = 0;

static uint32_t stub_tx_fifo[4];
static int stub_tx_head = 0, stub_tx_tail = 0, stub_tx_count = 0;

static char stub_tx_log[4096];
static int stub_tx_len = 0;

static char stub_rx_queue[4096];
static int stub_rx_head = 0, stub_rx_tail = 0, stub_rx_count = 0;

static uint64_t stub_timer_us = 1000000;

static uint32_t stub_region_read(uint32_t *regs, int nwords, uint32_t addr,
                                 uint32_t base)
{
    uint32_t off = (addr - base) / 4u;
    if (off >= (uint32_t)nwords) {
        return 0;
    }
    return regs[off];
}

static void stub_region_write(uint32_t *regs, int nwords, uint32_t addr,
                              uint32_t base, uint32_t value)
{
    uint32_t off = (addr - base) / 4u;
    if (off < (uint32_t)nwords) {
        regs[off] = value;
    }
}

uint32_t aafi_hw_read(uint32_t addr)
{
    /* RESETS */
    if (addr == AAFI_RESETS_BASE + AAFI_RESETS_RESET_OFF) {
        return stub_reset;
    }
    if (addr == AAFI_RESETS_BASE + AAFI_RESETS_RESET_DONE_OFF) {
        return stub_reset_done;
    }
    /* TIMER */
    if (addr == AAFI_TIMER_BASE + AAFI_TIMER_TIMELW_OFF) {
        uint32_t lo = (uint32_t)stub_timer_us;
        stub_timer_us++;
        return lo;
    }
    if (addr == AAFI_TIMER_BASE + AAFI_TIMER_TIMEHW_OFF) {
        return (uint32_t)(stub_timer_us >> 32);
    }
    /* UART0 data / flags */
    if (addr == AAFI_UART0_BASE + AAFI_UART_FR_OFF) {
        return stub_rx_count == 0 ? AAFI_UART_FR_RXFE_BIT : 0;
    }
    if (addr == AAFI_UART0_BASE + AAFI_UART_DR_OFF) {
        char c = 0;
        if (stub_rx_count > 0) {
            c = stub_rx_queue[stub_rx_tail];
            stub_rx_tail = (stub_rx_tail + 1) % 4096;
            stub_rx_count--;
        }
        return (uint32_t)(uint8_t)c;
    }
    /* PIO0 level / IRQ */
    if (addr == AAFI_PIO0_BASE + AAFI_PIO_FLEVEL_OFF) {
        return (uint32_t)stub_tx_count; /* TX0 level in the low nibble */
    }
    if (addr == AAFI_PIO0_BASE + AAFI_PIO_IRQ_OFF) {
        return stub_irq;
    }
    /* Generic regions */
    if (addr >= AAFI_IO_BANK0_BASE && addr < AAFI_IO_BANK0_BASE + 0x400u) {
        return stub_region_read(stub_io_bank0, 0x100, addr,
                                AAFI_IO_BANK0_BASE);
    }
    if (addr >= AAFI_PADS_BANK0_BASE &&
        addr < AAFI_PADS_BANK0_BASE + 0x400u) {
        return stub_region_read(stub_pads_bank0, 0x100, addr,
                                AAFI_PADS_BANK0_BASE);
    }
    if (addr >= AAFI_UART0_BASE && addr < AAFI_UART0_BASE + 0x100u) {
        return stub_region_read(stub_uart0, 0x40, addr, AAFI_UART0_BASE);
    }
    if (addr >= AAFI_PIO0_BASE && addr < AAFI_PIO0_BASE + 0x400u) {
        return stub_region_read(stub_pio0, 0x100, addr, AAFI_PIO0_BASE);
    }
    return 0;
}

void aafi_hw_write(uint32_t addr, uint32_t value)
{
    /* RESETS: normal write and the atomic CLEAR alias. */
    if (addr == AAFI_RESETS_BASE + AAFI_RESETS_RESET_OFF) {
        stub_reset = value;
        stub_reset_done &= ~value;
        return;
    }
    if (addr == AAFI_RESETS_BASE + 0x2000u + AAFI_RESETS_RESET_OFF) {
        stub_reset &= ~value;
        stub_reset_done |= value;
        return;
    }
    /* UART0 TX data -> the TX log. */
    if (addr == AAFI_UART0_BASE + AAFI_UART_DR_OFF) {
        if (stub_tx_len < (int)sizeof(stub_tx_log) - 1) {
            stub_tx_log[stub_tx_len++] = (char)(value & 0xFFu);
            stub_tx_log[stub_tx_len] = '\0';
        }
        return;
    }
    /* PIO0 TX FIFO push. */
    if (addr == AAFI_PIO0_BASE + AAFI_PIO_TXF0_OFF) {
        if (stub_tx_count < 4) {
            stub_tx_fifo[stub_tx_head] = value;
            stub_tx_head = (stub_tx_head + 1) % 4;
            stub_tx_count++;
        }
        return;
    }
    /* PIO0 IRQ: write-1-to-clear. */
    if (addr == AAFI_PIO0_BASE + AAFI_PIO_IRQ_OFF) {
        stub_irq &= ~value;
        return;
    }
    /* Generic regions */
    if (addr >= AAFI_IO_BANK0_BASE && addr < AAFI_IO_BANK0_BASE + 0x400u) {
        stub_region_write(stub_io_bank0, 0x100, addr, AAFI_IO_BANK0_BASE,
                          value);
        return;
    }
    if (addr >= AAFI_PADS_BANK0_BASE &&
        addr < AAFI_PADS_BANK0_BASE + 0x400u) {
        stub_region_write(stub_pads_bank0, 0x100, addr, AAFI_PADS_BANK0_BASE,
                          value);
        return;
    }
    if (addr >= AAFI_UART0_BASE && addr < AAFI_UART0_BASE + 0x100u) {
        stub_region_write(stub_uart0, 0x40, addr, AAFI_UART0_BASE, value);
        return;
    }
    if (addr >= AAFI_PIO0_BASE && addr < AAFI_PIO0_BASE + 0x400u) {
        stub_region_write(stub_pio0, 0x100, addr, AAFI_PIO0_BASE, value);
        return;
    }
}

/* ---- test helpers ---- */

static void stub_feed_rx(const char *s)
{
    while (*s != '\0') {
        stub_rx_queue[stub_rx_head] = *s;
        stub_rx_head = (stub_rx_head + 1) % 4096;
        stub_rx_count++;
        s++;
    }
}

static int stub_log_contains(const char *s)
{
    return strstr(stub_tx_log, s) != NULL;
}

static void stub_log_clear(void)
{
    stub_tx_len = 0;
    stub_tx_log[0] = '\0';
}

/* Simulate the state machine pulling both words out of the TX FIFO. */
static void stub_pio_consume_tx(void)
{
    stub_tx_head = 0;
    stub_tx_tail = 0;
    stub_tx_count = 0;
}

static void stub_pio_raise_irq(int n)
{
    stub_irq |= (1u << n);
}

/* Feed one line and run the loop until the command is dispatched. */
static void dispatch_line(aafi_fw_t *fw, const char *line)
{
    int tries = 0;
    stub_feed_rx(line);
    while (tries < 200) {
        if (aafi_fw_loop_once(fw) == 1) {
            return;
        }
        tries++;
    }
    AAFI_CHECK_MSG(0, "line was never dispatched: %s", line);
}

int main(void)
{
    aafi_fw_t fw;
    int i;

    aafi_fw_init(&fw, 125000000u);

    /* Init: banner, program, SM config, GPIO, UART divisor. */
    AAFI_CHECK(stub_log_contains("AAFI 0.1.0 ready sysclk=125000000\n"));
    for (i = 0; i < AAFI_PIO_PROGRAM_LEN; i++) {
        uint32_t w = stub_region_read(stub_pio0, 0x100,
                                      AAFI_PIO0_BASE +
                                          AAFI_PIO_INSTR_MEM_OFF +
                                          (uint32_t)i * 4u,
                                      AAFI_PIO0_BASE);
        AAFI_CHECK_MSG(w == aafi_pio_program[i],
                       "instr %d: got 0x%04x want 0x%04x", i, w,
                       aafi_pio_program[i]);
    }
    AAFI_CHECK(stub_region_read(stub_pio0, 0x100,
                                AAFI_PIO0_BASE +
                                    AAFI_PIO_SM_CLKDIV_OFF(0),
                                AAFI_PIO0_BASE) == 0x00010000u);
    AAFI_CHECK(stub_region_read(stub_pio0, 0x100,
                                AAFI_PIO0_BASE +
                                    AAFI_PIO_SM_PINCTRL_OFF(0),
                                AAFI_PIO0_BASE) == 0x04100000u);
    AAFI_CHECK(stub_region_read(stub_pio0, 0x100,
                                AAFI_PIO0_BASE +
                                    AAFI_PIO_SM_EXECCTRL_OFF(0),
                                AAFI_PIO0_BASE) == 0);
    AAFI_CHECK(stub_region_read(stub_pio0, 0x100,
                                AAFI_PIO0_BASE +
                                    AAFI_PIO_SM_SHIFTCTRL_OFF(0),
                                AAFI_PIO0_BASE) == 0);
    AAFI_CHECK((stub_region_read(stub_pio0, 0x100,
                                 AAFI_PIO0_BASE + AAFI_PIO_CTRL_OFF,
                                 AAFI_PIO0_BASE) &
                AAFI_PIO_CTRL_SM_ENABLE(0)) != 0);
    AAFI_CHECK(stub_region_read(stub_io_bank0, 0x100,
                                AAFI_IO_BANK0_BASE +
                                    AAFI_GPIO_CTRL_OFF(0),
                                AAFI_IO_BANK0_BASE) == 6u);
    AAFI_CHECK(stub_region_read(stub_io_bank0, 0x100,
                                AAFI_IO_BANK0_BASE +
                                    AAFI_GPIO_CTRL_OFF(1),
                                AAFI_IO_BANK0_BASE) == 6u);
    AAFI_CHECK(stub_region_read(stub_io_bank0, 0x100,
                                AAFI_IO_BANK0_BASE +
                                    AAFI_GPIO_CTRL_OFF(16),
                                AAFI_IO_BANK0_BASE) == 2u);
    AAFI_CHECK(stub_region_read(stub_io_bank0, 0x100,
                                AAFI_IO_BANK0_BASE +
                                    AAFI_GPIO_CTRL_OFF(17),
                                AAFI_IO_BANK0_BASE) == 2u);
    /* 125 MHz / (16 * 115200): IBRD 67, FBRD 52. */
    AAFI_CHECK(stub_region_read(stub_uart0, 0x40,
                                AAFI_UART0_BASE + AAFI_UART_IBRD_OFF,
                                AAFI_UART0_BASE) == 67u);
    AAFI_CHECK(stub_region_read(stub_uart0, 0x40,
                                AAFI_UART0_BASE + AAFI_UART_FBRD_OFF,
                                AAFI_UART0_BASE) == 52u);
    AAFI_CHECK(stub_region_read(stub_uart0, 0x40,
                                AAFI_UART0_BASE + AAFI_UART_LCR_H_OFF,
                                AAFI_UART0_BASE) == 0x70u);
    AAFI_CHECK(stub_region_read(stub_uart0, 0x40,
                                AAFI_UART0_BASE + AAFI_UART_CR_OFF,
                                AAFI_UART0_BASE) == 0x301u);
    AAFI_CHECK((stub_reset_done &
                (AAFI_RESETS_PIO0_BIT | AAFI_RESETS_UART0_BIT)) ==
               (AAFI_RESETS_PIO0_BIT | AAFI_RESETS_UART0_BIT));

    /* Timestamps increase. */
    {
        uint64_t t1 = aafi_fw_timestamp_us();
        uint64_t t2 = aafi_fw_timestamp_us();
        AAFI_CHECK(t2 > t1);
    }

    /* PING */
    stub_log_clear();
    dispatch_line(&fw, "PING\n");
    AAFI_CHECK(stub_log_contains("PONG aafi 0.1.0\n"));

    /* ARM with delay 0 is rejected. */
    stub_log_clear();
    dispatch_line(&fw, "ARM 0 5\n");
    AAFI_CHECK(stub_log_contains("ERR bad-arm\n"));
    AAFI_CHECK(fw.armed == 0);

    /* ARM 100 5 succeeds and queues the pair. */
    stub_log_clear();
    dispatch_line(&fw, "ARM 100 5\n");
    AAFI_CHECK(stub_log_contains("ARMED 100 5\n"));
    AAFI_CHECK(fw.armed == 1);
    AAFI_CHECK(stub_tx_count == 2);
    AAFI_CHECK(stub_tx_fifo[0] == 100);
    AAFI_CHECK(stub_tx_fifo[1] == 5);

    /* A second ARM while the FIFO is busy is rejected. */
    stub_log_clear();
    dispatch_line(&fw, "ARM 200 5\n");
    AAFI_CHECK(stub_log_contains("ERR busy\n"));

    /* The state machine consumes the pair; re-ARM works. */
    stub_pio_consume_tx();
    stub_log_clear();
    dispatch_line(&fw, "ARM 200 5\n");
    AAFI_CHECK(stub_log_contains("ARMED 200 5\n"));

    /* Poll: no IRQ yet, then the IRQ fires. */
    AAFI_CHECK(aafi_fw_poll(&fw) == 0);
    stub_pio_raise_irq(0);
    AAFI_CHECK(aafi_fw_poll(&fw) == 1);
    AAFI_CHECK(fw.done == 1);
    AAFI_CHECK(fw.armed == 0);
    AAFI_CHECK(fw.done_us > fw.arm_us);
    AAFI_CHECK(stub_irq == 0); /* the firmware cleared it */
    stub_pio_consume_tx();

    /* STATUS reports the shot. */
    {
        char *p;
        long delta = -1;
        stub_log_clear();
        dispatch_line(&fw, "STATUS\n");
        AAFI_CHECK(stub_log_contains("STATUS armed=0 done=1"));
        p = strstr(stub_tx_log, "delta_us=");
        if (p != NULL) {
            delta = strtol(p + 9, NULL, 10);
        }
        AAFI_CHECK(delta > 0);
    }

    /* RESET clears the shot state and restarts the SM. */
    stub_log_clear();
    dispatch_line(&fw, "RESET\n");
    AAFI_CHECK(stub_log_contains("RESET OK\n"));
    AAFI_CHECK(fw.armed == 0);
    AAFI_CHECK(fw.done == 0);
    AAFI_CHECK((stub_region_read(stub_pio0, 0x100,
                                 AAFI_PIO0_BASE + AAFI_PIO_CTRL_OFF,
                                 AAFI_PIO0_BASE) &
                AAFI_PIO_CTRL_SM_RESTART(0)) != 0);

    /* Unknown command. */
    stub_log_clear();
    dispatch_line(&fw, "BOGUS\n");
    AAFI_CHECK(stub_log_contains("ERR unknown\n"));

    /* An over-long line is reported once at the newline. */
    {
        char long_line[120];
        int k;
        for (k = 0; k < 110; k++) {
            long_line[k] = 'x';
        }
        long_line[110] = '\n';
        long_line[111] = '\0';
        stub_log_clear();
        dispatch_line(&fw, long_line);
        AAFI_CHECK(stub_log_contains("ERR line-too-long\n"));
    }

    /* Re-ARM after reset works. */
    stub_log_clear();
    dispatch_line(&fw, "ARM 50 3\n");
    AAFI_CHECK(stub_log_contains("ARMED 50 3\n"));
    AAFI_CHECK(fw.armed == 1);

    return aafi_test_finish("test_firmware");
}
