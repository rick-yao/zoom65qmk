// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/* Wear-leveling EEPROM in 8 KB empty gap of 128 KB AT32F415RB internal Flash:
 * Sectors 110..117 (110 * 1 KB = 0x1B800 -> 0x0801B800..0x0801D7FF, 4 KB logical).
 * Leaves 0x0801E400..0x0801FFFF (factory UID license block & stock VIA area) 100% untouched! */
#define WEAR_LEVELING_EFL_FIRST_SECTOR 110
#define WEAR_LEVELING_BACKING_SIZE 8192
#define WEAR_LEVELING_LOGICAL_SIZE 4096
#define BACKING_STORE_WRITE_SIZE 2

/* Wireless/battery critical: QMK auto-defines NO_USB_STARTUP_CHECK with BLUETOOTH_ENABLE=yes
 * so protocol_pre_task() never blocks in while(USB_DRIVER.state == USB_SUSPENDED).
 * USB PC-sleep RGB dimming and remote wakeup are handled directly in zoom65_v2_wireless.c. */
#ifndef NO_USB_STARTUP_CHECK
#    define NO_USB_STARTUP_CHECK
#endif

/* Default to standard 6KRO on USB wired mode (NKRO remains compiled in and toggleable via Vial).
 * Standard 6KRO ensures macOS native Caps Lock short-tap (input source switch) vs long-press works
 * cleanly without the macOS + QMK NKRO Caps Lock conflict. */
#define NKRO_DEFAULT_ON false

/* Support 6 dynamic keymap layers matching stock firmware */
#define DYNAMIC_KEYMAP_LAYER_COUNT 6

/* Power, USB VBUS, Charging, and Battery ADC pins */
#define ZOOM65_VBUS_PIN A9
#define ZOOM65_CHRG_PIN A0
#define ZOOM65_BAT_ADC_PIN C3
#define ADC_RESOLUTION 12
/* High-impedance 6:1 LiPo voltage divider requires long ADC sample time (239.5 cycles = 13.3 us @ 18 MHz) */
#define ADC_SAMPLING_RATE ADC_SAMPLE_239P5

/* Bluetooth UART (USART2: PA2 TX, PA3 RX) and hardware reset/wake pin (PC2) */
#define ZOOM65_BT_SERIAL_DRIVER SD2
#define ZOOM65_BT_TX_PIN A2
#define ZOOM65_BT_RX_PIN A3
#define ZOOM65_BT_WAKE_PIN C2
#define ZOOM65_BT_BAUD 115200
#define ZOOM65_BT_DEVICE_NAME "Zoom65 V2 OpenQMK"

/* MY9373 3x16-ch RGB Matrix pins (SPI1 + TMR1_CH1 GCLK + 5-row PMOS scan) */
#define ZOOM65_RGB_POWER_PIN B2
#define ZOOM65_RGB_LE_PIN A4
#define ZOOM65_RGB_SCK_PIN A5
#define ZOOM65_RGB_MOSI_PIN A7
#define ZOOM65_RGB_GCLK_PIN A8
#define ZOOM65_RGB_ROW0_PIN C8
#define ZOOM65_RGB_ROW1_PIN C7
#define ZOOM65_RGB_ROW2_PIN C6
#define ZOOM65_RGB_ROW3_PIN B10
#define ZOOM65_RGB_ROW4_PIN F5

/* RGB Matrix configuration (71 physical LEDs on 5x16 matrix, verified from stock LED map @0x08016463) */
#ifdef RGB_MATRIX_ENABLE
#    define RGB_MATRIX_LED_COUNT 71
#    define RGB_MATRIX_MAXIMUM_BRIGHTNESS 200
#    define RGB_MATRIX_DEFAULT_VAL 128
#    define RGB_MATRIX_DEFAULT_MODE RGB_MATRIX_CYCLE_LEFT_RIGHT
#    define RGB_MATRIX_FRAMEBUFFER_EFFECTS
#    define RGB_MATRIX_KEYPRESSES
#    define ENABLE_RGB_MATRIX_ALPHAS_MODS
#    define ENABLE_RGB_MATRIX_GRADIENT_UP_DOWN
#    define ENABLE_RGB_MATRIX_GRADIENT_LEFT_RIGHT
#    define ENABLE_RGB_MATRIX_BREATHING
#    define ENABLE_RGB_MATRIX_CYCLE_ALL
#    define ENABLE_RGB_MATRIX_CYCLE_LEFT_RIGHT
#    define ENABLE_RGB_MATRIX_CYCLE_UP_DOWN
#    define ENABLE_RGB_MATRIX_RAINBOW_MOVING_CHEVRON
#    define ENABLE_RGB_MATRIX_SOLID_REACTIVE_SIMPLE
#    define ENABLE_RGB_MATRIX_SPLASH
#endif

/* Wait states / debounce */
#define DEBOUNCE 5

/* Bootmagic: hold Esc (0,0) while plugging USB to enter AT32 ROM DFU (0x1FFFAC00) */
#define BOOTMAGIC_ROW 0
#define BOOTMAGIC_COLUMN 0
