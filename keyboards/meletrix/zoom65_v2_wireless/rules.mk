# Custom linker script capping flash0 at 120 KB (0x08000000..0x0801DFFF)
# to strictly protect factory UID license area at 0x0801E400.
MCU_LDSCRIPT = AT32F415xC_ZOOM65V2
USE_CHIBIOS_CONTRIB = yes

# Emulated EEPROM in top 8 KB of 256 KB internal Flash (0x0803E000..0x0803FFFF)
EEPROM_DRIVER = wear_leveling
WEAR_LEVELING_DRIVER = embedded_flash

# Custom Bluetooth AT+HID UART driver (USART2 PA2/PA3 + PC2 wake)
BLUETOOTH_ENABLE = yes
BLUETOOTH_DRIVER = custom

# Custom 3x MY9373 RGB Matrix driver (SPI1 + TMR1 GCLK + TMR3 5-row scan)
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
    my9373_rgb.c
