// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#define VIAL_KEYBOARD_UID { 0x6A, 0x3D, 0x91, 0xC4, 0x2F, 0x85, 0xE7, 0x19 }

/* Unlock Vial by holding Esc (0,0) + Enter (2,13) */
#define VIAL_UNLOCK_COMBO_ROWS { 0, 2 }
#define VIAL_UNLOCK_COMBO_COLS { 0, 13 }

/* Vial dynamic feature capacities (fits comfortably in 4 KB logical wear-leveling EEPROM) */
#define VIAL_TAP_DANCE_ENTRIES 16
#define VIAL_COMBO_ENTRIES 16
#define VIAL_KEY_OVERRIDE_ENTRIES 16
#define DYNAMIC_KEYMAP_MACRO_COUNT 16
