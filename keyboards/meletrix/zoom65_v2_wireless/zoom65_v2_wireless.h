// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "quantum.h"

/* Custom keycodes matching Zoom65 V2 wireless functionality (mapped cleanly to QK_KB_0..QK_KB_7) */
enum zoom65_keycodes {
    KC_BT_HOST1 = QK_KB_0, // Short press: reconnect BT1; Long press (3s): pair BT1
    KC_BT_HOST2,           // Short press: reconnect BT2; Long press (3s): pair BT2
    KC_BT_HOST3,           // Short press: reconnect BT3; Long press (3s): pair BT3
    KC_OUT_USB,            // Switch output to USB wired mode
    KC_BT_SLEEP,           // Put Bluetooth module to deep sleep & turn off RGB
    KC_BAT_CHECK,          // Hold to display battery level (1..0 number row) on RGB
    KC_BT_DISCONN,         // Disconnect active Bluetooth host
    KC_ZOOM_DFU,           // Reboot into AT32 ROM USB DFU (0x1FFFAC00)
};
