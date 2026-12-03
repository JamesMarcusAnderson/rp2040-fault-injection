/* aafi_hal.h — from-scratch RP2040 register map for the glitch firmware.
 *
 * Part of the AutistAudit fault-injection engine (aafi). No vendor SDK,
 * no copied headers: these are the register addresses and bit fields
 * the firmware touches, with addresses from the RP2040 datasheet memory map.
 * Only the registers the firmware actually uses are defined here.
 *
 * Hardware access goes through aafi_hw_read / aafi_hw_write. On the
 * real target those are volatile pointer accesses. When AAFI_HOST_TEST
 * is defined (host test build), they are functions the test harness
 * provides, backed by a simulated register array — so the exact same
 * firmware source is exercised on this machine.
 *
 * Pinout (firmware default):
 *   GP0  trigger in   (PIO0, input; the victim raises it)
 *   GP1  crowbar out  (PIO0, output; drives the MOSFET gate)
 *   GP16 UART0 TX     (host link)
 *   GP17 UART0 RX     (host link)
 * UART0 is moved off GP0/GP1 on purpose: those pins belong to the
 * glitcher, not the console.
 */
#ifndef AAFI_HAL_H
#define AAFI_HAL_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- base addresses ---- */
#define AAFI_RESETS_BASE 0x4000C000u
#define AAFI_IO_BANK0_BASE 0x40014000u
#define AAFI_PADS_BANK0_BASE 0x4001C000u
#define AAFI_UART0_BASE 0x40034000u
#define AAFI_TIMER_BASE 0x40054000u
#define AAFI_PIO0_BASE 0x50200000u

/* ---- RESETS (offset from AAFI_RESETS_BASE) ---- */
#define AAFI_RESETS_RESET_OFF 0x00u
#define AAFI_RESETS_RESET_DONE_OFF 0x08u
#define AAFI_RESETS_PIO0_BIT (1u << 10)
#define AAFI_RESETS_UART0_BIT (1u << 21)

/* ---- IO_BANK0: GPIO n control is at 0x004 + n*8 ---- */
#define AAFI_GPIO_CTRL_OFF(n) (0x004u + (uint32_t)(n) * 8u)
#define AAFI_GPIO_FUNC_SIO 5u
#define AAFI_GPIO_FUNC_PIO0 6u
#define AAFI_GPIO_FUNC_UART 2u

/* ---- PADS_BANK0: GPIO n pad control is at 0x004 + n*4 ---- */
#define AAFI_PADS_GPIO_OFF(n) (0x004u + (uint32_t)(n) * 4u)
#define AAFI_PADS_OD_BIT (1u << 6)
#define AAFI_PADS_IE_BIT (1u << 7)
#define AAFI_PADS_DRIVE_SHIFT 4
#define AAFI_PADS_SLEWFAST_BIT (1u << 0)

/* ---- PIO0 (offsets from AAFI_PIO0_BASE) ---- */
#define AAFI_PIO_CTRL_OFF 0x000u
#define AAFI_PIO_FDEBUG_OFF 0x008u
#define AAFI_PIO_FLEVEL_OFF 0x00Cu
#define AAFI_PIO_TXF0_OFF 0x010u
#define AAFI_PIO_RXF0_OFF 0x020u
#define AAFI_PIO_IRQ_OFF 0x030u
#define AAFI_PIO_INSTR_MEM_OFF 0x048u
#define AAFI_PIO_SM_CLKDIV_OFF(sm) (0x0C8u + (uint32_t)(sm) * 0x18u)
#define AAFI_PIO_SM_EXECCTRL_OFF(sm) (0x0CCu + (uint32_t)(sm) * 0x18u)
#define AAFI_PIO_SM_SHIFTCTRL_OFF(sm) (0x0D0u + (uint32_t)(sm) * 0x18u)
#define AAFI_PIO_SM_PINCTRL_OFF(sm) (0x0DCu + (uint32_t)(sm) * 0x18u)
#define AAFI_PIO_CTRL_SM_ENABLE(sm) (1u << (sm))
#define AAFI_PIO_CTRL_SM_RESTART(sm) (1u << (4u + (sm)))
#define AAFI_PIO_CLKDIV_INT_SHIFT 16
#define AAFI_PIO_CLKDIV_FRAC_SHIFT 8
#define AAFI_PIO_PINCTRL_SET_COUNT_SHIFT 26
#define AAFI_PIO_PINCTRL_SET_BASE_SHIFT 20

/* ---- UART0 (offsets from AAFI_UART0_BASE) ---- */
#define AAFI_UART_DR_OFF 0x000u
#define AAFI_UART_FR_OFF 0x018u
#define AAFI_UART_IBRD_OFF 0x024u
#define AAFI_UART_FBRD_OFF 0x028u
#define AAFI_UART_LCR_H_OFF 0x02Cu
#define AAFI_UART_CR_OFF 0x030u
#define AAFI_UART_FR_TXFF_BIT (1u << 7)
#define AAFI_UART_FR_RXFE_BIT (1u << 4)
#define AAFI_UART_LCR_8BIT_FIFO (0x70u)
#define AAFI_UART_CR_ENABLE (0x301u)

/* ---- TIMER (offsets from AAFI_TIMER_BASE) ---- */
#define AAFI_TIMER_TIMEHW_OFF 0x008u
#define AAFI_TIMER_TIMELW_OFF 0x00Cu

/* ---- glitcher pinout ---- */
#define AAFI_PIN_TRIGGER 0
#define AAFI_PIN_CROWBAR 1
#define AAFI_PIN_UART_TX 16
#define AAFI_PIN_UART_RX 17

/* ---- hardware access ---- */
#ifdef AAFI_HOST_TEST
uint32_t aafi_hw_read(uint32_t addr);
void aafi_hw_write(uint32_t addr, uint32_t value);
#else
static inline uint32_t aafi_hw_read(uint32_t addr)
{
    return *(volatile uint32_t *)addr;
}
static inline void aafi_hw_write(uint32_t addr, uint32_t value)
{
    *(volatile uint32_t *)addr = value;
}
#endif

#ifdef __cplusplus
}
#endif

#endif /* AAFI_HAL_H */
