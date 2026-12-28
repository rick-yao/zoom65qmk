// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "quantum.h"

/* Custom keycodes:
 *   QK_KB_0..QK_KB_11 : 100% 1:1 with stock Zoom65 V2 Wireless RGB custom keycodes (USER00..USER11)
 *   QK_KB_12..QK_KB_14: Extra open-firmware utilities placed on unused Fn keys */
enum zoom65_keycodes {
    KC_ZOOM_MCTL = QK_KB_0, // Mission Control (macOS) / Task View (Win mode)
    KC_ZOOM_LPAD,           // Launchpad (macOS) / File Explorer (Win mode)
    KC_ZOOM_TASK,           // Task View (Win) / Mission Control (Mac mode)
    KC_ZOOM_EXPL,           // File Explorer (Win) / Launchpad (Mac mode)
    KC_WIN_MODE,            // Windows mode (unswap Alt/GUI, saved to EEPROM)
    KC_MAC_MODE,            // macOS mode (swap Alt/GUI, saved to EEPROM)
    KC_LAMP_TEST,           // Toggle full-board RGB lamp test (White -> R -> G -> B -> Off)
    KC_BT_SLEEP,            // Put Bluetooth module to deep sleep & turn off RGB
    KC_OUT_USB,             // Switch output to USB wired mode
    KC_BT_HOST1,            // Short press: reconnect BT1; Long press (3s): pair BT1
    KC_BT_HOST2,            // Short press: reconnect BT2; Long press (3s): pair BT2
    KC_BT_HOST3,            // Short press: reconnect BT3; Long press (3s): pair BT3
    KC_BAT_CHECK,           // Hold to display battery level (1..0 number row) on RGB
    KC_BT_DISCONN,          // Disconnect active Bluetooth host
    KC_ZOOM_DFU,            // Reboot into AT32 ROM USB DFU (0x1FFFAC00, USB-only guard)
};
