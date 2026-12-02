/* aafi_rp2040.ld — linker script for the RP2040 glitch firmware.
 *
 * FLASH starts at 0x10000000 (XIP). The first 256 bytes belong to the
 * second-stage bootloader, so .vectors is placed at 0x10000100 and
 * .text follows it. SRAM is 264 KB at 0x20000000; the stack grows
 * down from the top of SRAM.
 *
 * The firmware is small (a few KB); the whole image fits in flash
 * with room to spare. No heap is used.
 */
MEMORY
{
    FLASH (rx) : ORIGIN = 0x10000000, LENGTH = 2048K
    SRAM (rwx) : ORIGIN = 0x20000000, LENGTH = 264K
}

ENTRY(aafi_reset_handler)

SECTIONS
{
    /* Vector table, after the 256-byte second-stage bootloader. */
    .vectors 0x10000100 :
    {
        KEEP(*(.vectors))
    } > FLASH

    .text :
    {
        *(.text*)
        *(.rodata*)
        . = ALIGN(4);
    } > FLASH

    _sidata = LOADADDR(.data);

    .data :
    {
        _sdata = .;
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > SRAM AT > FLASH

    .bss :
    {
        _sbss = .;
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > SRAM

    _estack = ORIGIN(SRAM) + LENGTH(SRAM);
}
