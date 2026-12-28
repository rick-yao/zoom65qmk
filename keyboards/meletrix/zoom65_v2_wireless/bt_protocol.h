// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BT_STATE_IDLE = 0,
    BT_STATE_PAIRING,
    BT_STATE_CONNECTED,
    BT_STATE_DISCONNECTED,
    BT_STATE_SLEEP,
} bt_conn_state_t;

typedef struct {
    bt_conn_state_t state;
    uint8_t         led_state;    // HID LED byte from +LEDPAGE:<hex>
    bool            system_ready; // true after "System is up"
    bool            uart_asleep;  // true after +EVENT:0040/0080, false after +EVENT:0100
    bool            last_ok;      // true after "OK"
    bool            last_error;   // true after "ERROR"
    uint16_t        last_event;   // raw hex event from +EVENT:<hex>
} bt_parser_state_t;

void bt_parser_init(bt_parser_state_t *st);
bool bt_parser_feed_line(bt_parser_state_t *st, const char *line);

// Exact binary AT+HID= encoders matching disassembled stock firmware:
// Keyboard: "AT+HID=" + [0x08, 0x01, mods, k0, k1, k2, k3, k4, k5] + "\r\n" (18 bytes)
size_t bt_encode_hid_keyboard(uint8_t *out, size_t out_cap, uint8_t mods, const uint8_t keys[6]);

// Consumer: "AT+HID=" + [0x07, 0x02, usage_lo, usage_hi, 0, 0, 0, 0] + "\r\n" (17 bytes)
size_t bt_encode_hid_consumer(uint8_t *out, size_t out_cap, uint16_t usage);

// Mouse: "AT+HID=" + [0x08, 0x05, buttons, x_lo, x_hi, y_lo, y_hi, wheel, pan] + "\r\n" (18 bytes)
// where x and y are sign-extended int8_t -> int16_t little-endian
size_t bt_encode_hid_mouse(uint8_t *out, size_t out_cap, uint8_t buttons, int8_t x, int8_t y, int8_t wheel, int8_t pan);

// Channel select: "AT+KEYBOARD=<1..3>\r\n" (returns 0 if ch outside 1..3)
size_t bt_encode_select_channel(char *out, size_t out_cap, uint8_t ch);

#ifdef __cplusplus
}
#endif
