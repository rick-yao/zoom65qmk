/*
 * Custom Linker Script for Meletrix Zoom65 V2 Wireless RGB (AT32F415RCT7-7)
 *
 * CRITICAL FLASH SAFETY LAYOUT (256 KB total: 0x08000000 .. 0x0803FFFF):
 *   0x08000000 .. 0x0801DFFF (120 KB): QMK / Vial Firmware (flash0)
 *   0x0801E000 .. 0x0801FFFF (  8 KB): RESERVED — Factory UID license block at 0x0801E400!
 *                                      NEVER erased or overwritten by firmware or EEPROM,
 *                                      guaranteeing 100% lossless rollback to stock firmware.
 *   0x0803C000 .. 0x0803C7FF (  2 KB): Blackbox crash & flight-recorder Flash sector (sector 120)
 *   0x0803E000 .. 0x0803FFFF (  8 KB): QMK Wear-Leveling EFL EEPROM backing store (sectors 124..127)
 *
 * SRAM LAYOUT (32 KB total: 0x20000000 .. 0x20007FFF):
 *   0x20000000 .. 0x20007BFF ( 31 KB): ram0 (stacks, .data, .bss, .heap, at32_dfu magic @ 0x20007BFC)
 *   0x20007C00 .. 0x20007FFF (  1 KB): blackbox_ram (NOLOAD .noinit ring buffer preserved across reset)
 */

MEMORY
{
    flash0 (rx) : org = 0x08000000, len = 120k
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
