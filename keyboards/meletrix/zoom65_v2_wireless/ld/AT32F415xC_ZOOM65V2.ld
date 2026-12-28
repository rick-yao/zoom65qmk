/*
 * Custom Linker Script for Meletrix Zoom65 V2 Wireless RGB (AT32F415RBT7, 128 KB Flash, 1 KB sectors)
 *
 * CRITICAL FLASH SAFETY LAYOUT (128 KB total: 0x08000000 .. 0x0801FFFF, verified live via DFU):
 *   0x08000000 .. 0x0801AFFF (108 KB, sectors   0..107): QMK / Vial Firmware (flash0)
 *   0x0801B000 .. 0x0801B3FF (  1 KB, sector  108     ): Blackbox crash & flight-recorder Flash sector
 *   0x0801B400 .. 0x0801B7FF (  1 KB, sector  109     ): Guard sector (0xFF)
 *   0x0801B800 .. 0x0801D7FF (  8 KB, sectors 110..117): QMK Wear-Leveling EFL EEPROM (4 KB logical)
 *   0x0801D800 .. 0x0801E3FF (  3 KB, sectors 118..120): Guard band (0xFF)
 *   0x0801E400 .. 0x0801FFFF (  7 KB, sectors 121..127): RESERVED — Factory UID license block at
 *                                                        0x0801E400/0x0801E800 & stock VIA config!
 *                                                        NEVER erased or overwritten, guaranteeing
 *                                                        100% lossless rollback to stock firmware.
 *
 * SRAM LAYOUT (32 KB total: 0x20000000 .. 0x20007FFF):
 *   0x20000000 .. 0x20007BFF ( 31 KB): ram0 (stacks, .data, .bss, .heap, at32_dfu magic @ 0x20007BFC)
 *   0x20007C00 .. 0x20007FFF (  1 KB): blackbox_ram (NOLOAD .noinit ring buffer preserved across reset)
 */

MEMORY
{
    flash0 (rx) : org = 0x08000000, len = 108k
    flash1 (rx) : org = 0x00000000, len = 0
    flash2 (rx) : org = 0x00000000, len = 0
    flash3 (rx) : org = 0x00000000, len = 0
    flash4 (rx) : org = 0x00000000, len = 0
    flash5 (rx) : org = 0x00000000, len = 0
    flash6 (rx) : org = 0x00000000, len = 0
    flash7 (rx) : org = 0x00000000, len = 0
    ram0   (wx) : org = 0x20000000, len = 31k
    blackbox_ram (wx) : org = 0x20007C00, len = 1k
    ram1   (wx) : org = 0x00000000, len = 0
    ram2   (wx) : org = 0x00000000, len = 0
    ram3   (wx) : org = 0x00000000, len = 0
    ram4   (wx) : org = 0x00000000, len = 0
    ram5   (wx) : org = 0x00000000, len = 0
    ram6   (wx) : org = 0x00000000, len = 0
    ram7   (wx) : org = 0x00000000, len = 0
}

SECTIONS
{
    .blackbox_noinit (NOLOAD) : ALIGN(4)
    {
        __blackbox_start__ = .;
        KEEP(*(.blackbox_noinit))
        __blackbox_end__ = .;
    } > blackbox_ram
}

REGION_ALIAS("VECTORS_FLASH", flash0);
REGION_ALIAS("VECTORS_FLASH_LMA", flash0);

REGION_ALIAS("XTORS_FLASH", flash0);
REGION_ALIAS("XTORS_FLASH_LMA", flash0);

REGION_ALIAS("TEXT_FLASH", flash0);
REGION_ALIAS("TEXT_FLASH_LMA", flash0);

REGION_ALIAS("RODATA_FLASH", flash0);
REGION_ALIAS("RODATA_FLASH_LMA", flash0);

REGION_ALIAS("VARIOUS_FLASH", flash0);
REGION_ALIAS("VARIOUS_FLASH_LMA", flash0);

REGION_ALIAS("RAM_INIT_FLASH_LMA", flash0);

REGION_ALIAS("MAIN_STACK_RAM", ram0);
REGION_ALIAS("PROCESS_STACK_RAM", ram0);

REGION_ALIAS("DATA_RAM", ram0);
REGION_ALIAS("DATA_RAM_LMA", flash0);

REGION_ALIAS("BSS_RAM", ram0);
REGION_ALIAS("HEAP_RAM", ram0);

INCLUDE rules.ld
