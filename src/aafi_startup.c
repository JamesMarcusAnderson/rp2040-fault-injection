/* aafi_startup.c — bare-metal Cortex-M0+ startup for the RP2040.
 *
 * Part of the AutistAudit fault-injection engine (aafi). Vector table
 * at the start of the program image, .data copy from flash, .bss
 * zero, then main(). The firmware uses polling only, so every
 * interrupt slot points at the default handler (an infinite loop).
 * The first 256 bytes of flash belong to the second-stage bootloader;
 * the linker script places .vectors at 0x10000100.
 *
 * Compiled only by the ARM cross-compiler (the firmware-elf target);
 * it is not part of the host build.
 */
#include <stdint.h>

extern uint32_t _estack;
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;
extern uint32_t _sbss;
extern uint32_t _ebss;

extern int main(void);

void aafi_reset_handler(void)
{
    uint32_t *src = &_sidata;
    uint32_t *dst = &_sdata;
    while (dst < &_edata) {
        *dst++ = *src++;
    }
    dst = &_sbss;
    while (dst < &_ebss) {
        *dst++ = 0;
    }
    main();
    for (;;) {
        /* main() never returns; if it does, halt here */
    }
}

void aafi_default_handler(void)
{
    for (;;) {
        /* an unexpected interrupt or fault: halt */
    }
}

__attribute__((weak, alias("aafi_default_handler")))
void aafi_nmi_handler(void);
__attribute__((weak, alias("aafi_default_handler")))
void aafi_hardfault_handler(void);
__attribute__((weak, alias("aafi_default_handler")))
void aafi_svc_handler(void);
__attribute__((weak, alias("aafi_default_handler")))
void aafi_pendsv_handler(void);
__attribute__((weak, alias("aafi_default_handler")))
void aafi_systick_handler(void);

__attribute__((section(".vectors"), used))
const void *aafi_vectors[] = {
    &_estack,              /* initial stack pointer */
    aafi_reset_handler,    /* reset */
    aafi_nmi_handler,      /* NMI */
    aafi_hardfault_handler, /* HardFault */
    0, 0, 0, 0, 0, 0, 0,   /* reserved */
    aafi_svc_handler,      /* SVCall */
    0, 0,                  /* reserved */
    aafi_pendsv_handler,   /* PendSV */
    aafi_systick_handler,  /* SysTick */
    /* IRQ 0..31: all unhandled by this firmware */
    aafi_default_handler, aafi_default_handler, aafi_default_handler,
    aafi_default_handler, aafi_default_handler, aafi_default_handler,
    aafi_default_handler, aafi_default_handler, aafi_default_handler,
    aafi_default_handler, aafi_default_handler, aafi_default_handler,
    aafi_default_handler, aafi_default_handler, aafi_default_handler,
    aafi_default_handler, aafi_default_handler, aafi_default_handler,
    aafi_default_handler, aafi_default_handler, aafi_default_handler,
    aafi_default_handler, aafi_default_handler, aafi_default_handler,
    aafi_default_handler, aafi_default_handler, aafi_default_handler,
    aafi_default_handler, aafi_default_handler, aafi_default_handler,
    aafi_default_handler, aafi_default_handler,
};
