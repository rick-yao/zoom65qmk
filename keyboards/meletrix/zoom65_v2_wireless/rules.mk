# Custom linker script capping flash0 at 108 KB (0x08000000..0x0801AFFF)
# to strictly protect Blackbox (0x0801B000), EEPROM (0x0801B800), and UID (0x0801E400).
MCU_LDSCRIPT = AT32F415xC_ZOOM65V2
USE_CHIBIOS_CONTRIB = yes

# Emulated EEPROM in 8 KB of 128 KB internal Flash (sectors 110..117, 0x0801B800..0x0801D7FF)
# Uses RGB-safe custom EFL driver (zoom65_efl.c) that cuts PB2 & TMR1_OVF before Flash erase/program.
EEPROM_DRIVER = wear_leveling
WEAR_LEVELING_DRIVER = custom

# Custom Bluetooth AT+HID UART driver (USART2 PA2/PA3 + PC2 wake)
BLUETOOTH_ENABLE = yes
BLUETOOTH_DRIVER = custom

# Custom 3x MY9373 RGB Matrix driver (SPI1 + bare-metal TMR1 exact 128-GCLK 5-row scan)
RGB_MATRIX_ENABLE = yes
RGB_MATRIX_DRIVER = custom

# Battery voltage ADC (PC3 / ADC1 CH13)
ANALOG_DRIVER_REQUIRED = yes

# Keyboard hardware modules
SRC += \
    blackbox.c \
    bt_protocol.c \
    bt_uart.c \
    battery.c \
    my9373_protocol.c \
    my9373_rgb.c \
    zoom65_efl.c
