// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "bt_protocol.h"

#include <string.h>

static bool is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

static bool slice_equals(const char *s, size_t len, const char *lit) {
    size_t lit_len = strlen(lit);
    return len == lit_len && memcmp(s, lit, lit_len) == 0;
}

static bool slice_starts_with(const char *s, size_t len, const char *prefix) {
    size_t pre_len = strlen(prefix);
    return len >= pre_len && memcmp(s, prefix, pre_len) == 0;
}

static bool slice_contains(const char *s, size_t len, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0 || nlen > len) {
        return false;
    }
    for (size_t i = 0; i <= len - nlen; i++) {
        if (memcmp(s + i, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

static bool parse_hex_u16(const char *s, size_t len, uint16_t *out_val) {
    size_t i = 0;
    while (i < len && is_ws(s[i])) {
        i++;
    }
    if (i + 2 <= len && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
        i += 2;
    }

    uint32_t acc    = 0;
    size_t   digits = 0;
    while (i < len) {
        char    c = s[i];
        uint8_t d = 0;
        if (c >= '0' && c <= '9') {
            d = (uint8_t)(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            d = (uint8_t)(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            d = (uint8_t)(c - 'A' + 10);
        } else {
            return false;
        }

        acc = (acc << 4) | d;
        if (acc > 0xFFFFU) {
            return false;
        }
        digits++;
        i++;
    }

    if (digits == 0) {
        return false;
    }

    *out_val = (uint16_t)acc;
    return true;
}

void bt_parser_init(bt_parser_state_t *st) {
    if (st == NULL) {
        return;
    }
    memset(st, 0, sizeof(*st));
    st->state = BT_STATE_IDLE;
}

bool bt_parser_feed_line(bt_parser_state_t *st, const char *line) {
    if (st == NULL || line == NULL) {
        return false;
    }

    const char *start = line;
    while (*start != '\0' && is_ws(*start)) {
        start++;
    }

    size_t len = strlen(start);
    while (len > 0 && is_ws(start[len - 1])) {
        len--;
    }

    if (len == 0) {
        return false;
    }

    if (slice_equals(start, len, "OK")) {
        st->last_ok    = true;
        st->last_error = false;
        return true;
    }

    if (slice_equals(start, len, "ERROR") || slice_starts_with(start, len, "ERROR:")) {
        st->last_error = true;
        st->last_ok    = false;
        return true;
    }

    if (slice_contains(start, len, "System is up")) {
        st->system_ready = true;
        st->state        = BT_STATE_IDLE;
        return true;
    }

    if (slice_starts_with(start, len, "+EVENT:")) {
        uint16_t ev = 0;
        if (!parse_hex_u16(start + 7, len - 7, &ev)) {
            return false;
        }
        st->last_event = ev;

        if (ev & 0x0004U) {
            st->state = BT_STATE_CONNECTED;
        } else if (ev & (0x0010U | 0x0008U)) {
            st->state = BT_STATE_DISCONNECTED;
        } else if (ev & 0x0002U) {
            st->state = BT_STATE_PAIRING;
        } else if (ev & 0x0020U) {
            /* 0x0020 is bond/pairing-info update or reconnect status:
             * NEVER overwrite BT_STATE_CONNECTED when a host finishes bonding! */
            if (st->state != BT_STATE_CONNECTED) {
                st->state = BT_STATE_PAIRING;
            }
        } else if (ev & (0x0040U | 0x0080U)) {
            st->state = BT_STATE_SLEEP;
        } else if (ev & (0x0001U | 0x0100U)) {
            st->state = BT_STATE_IDLE;
        }
        return true;
    }

    if (slice_starts_with(start, len, "+LEDPAGE:")) {
        uint16_t led = 0;
        if (!parse_hex_u16(start + 9, len - 9, &led)) {
            return false;
        }
        st->led_state = (uint8_t)(led & 0xFFU);
        return true;
    }

    /* AT+CONN? response contains "Disconnect" or "Connected" (check Disconnect first) */
    if (slice_contains(start, len, "Disconnect")) {
        st->state = BT_STATE_DISCONNECTED;
        return true;
    }

    if (slice_contains(start, len, "Connected")) {
        st->state = BT_STATE_CONNECTED;
        return true;
    }

    return false;
}

size_t bt_encode_hid_keyboard(uint8_t *out, size_t out_cap, uint8_t mods, const uint8_t keys[6]) {
    static const uint8_t prefix[7] = {'A', 'T', '+', 'H', 'I', 'D', '='};
    if (out == NULL || out_cap < 18U) {
        return 0;
    }

    memcpy(out, prefix, sizeof(prefix));
    out[7] = 0x08U;
    out[8] = 0x01U;
    out[9] = mods;
    if (keys != NULL) {
        memcpy(out + 10, keys, 6U);
    } else {
        memset(out + 10, 0, 6U);
    }
    out[16] = '\r';
    out[17] = '\n';
    return 18U;
}

size_t bt_encode_hid_consumer(uint8_t *out, size_t out_cap, uint16_t usage) {
    static const uint8_t prefix[7] = {'A', 'T', '+', 'H', 'I', 'D', '='};
    if (out == NULL || out_cap < 17U) {
        return 0;
    }

    memcpy(out, prefix, sizeof(prefix));
    out[7]  = 0x07U;
    out[8]  = 0x02U;
    out[9]  = (uint8_t)(usage & 0xFFU);
    out[10] = (uint8_t)((usage >> 8) & 0xFFU);
    out[11] = 0x00U;
    out[12] = 0x00U;
    out[13] = 0x00U;
    out[14] = 0x00U;
    out[15] = '\r';
    out[16] = '\n';
    return 17U;
}

size_t bt_encode_hid_mouse(uint8_t *out, size_t out_cap, uint8_t buttons, int8_t x, int8_t y, int8_t wheel, int8_t pan) {
    static const uint8_t prefix[7] = {'A', 'T', '+', 'H', 'I', 'D', '='};
    if (out == NULL || out_cap < 18U) {
        return 0;
    }

    uint16_t x16 = (uint16_t)(int16_t)x;
    uint16_t y16 = (uint16_t)(int16_t)y;

    memcpy(out, prefix, sizeof(prefix));
    out[7]  = 0x08U;
    out[8]  = 0x05U;
    out[9]  = buttons;
    out[10] = (uint8_t)(x16 & 0xFFU);
    out[11] = (uint8_t)((x16 >> 8) & 0xFFU);
    out[12] = (uint8_t)(y16 & 0xFFU);
    out[13] = (uint8_t)((y16 >> 8) & 0xFFU);
    out[14] = (uint8_t)wheel;
    out[15] = (uint8_t)pan;
    out[16] = '\r';
    out[17] = '\n';
    return 18U;
}

size_t bt_encode_select_channel(char *out, size_t out_cap, uint8_t ch) {
    static const char prefix[] = "AT+KEYBOARD=";
    if (out == NULL || ch < 1U || ch > 3U || out_cap < 16U) {
        return 0;
    }

    memcpy(out, prefix, sizeof(prefix) - 1U);
    out[12] = (char)('0' + ch);
    out[13] = '\r';
    out[14] = '\n';
    out[15] = '\0';
    return 15U;
}
