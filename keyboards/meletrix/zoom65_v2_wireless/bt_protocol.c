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

static const char *find_slice(const char *s, size_t len, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0 || nlen > len) {
        return NULL;
    }
    for (size_t i = 0; i <= len - nlen; i++) {
        if (memcmp(s + i, needle, nlen) == 0) {
            return s + i;
        }
    }
    return NULL;
}

static bool slice_contains(const char *s, size_t len, const char *needle) {
    return find_slice(s, len, needle) != NULL;
}

/* Parse leading hexadecimal digits (matching stock sscanf("+EVENT:%x") / "+LEDPAGE:%x").
 * Stops cleanly at the first non-hex delimiter so concatenated tokens like
 * "+EVENT:0004+LEDPAGE:00", "+EVENT:0004,1", or "OK+EVENT:0004" parse reliably. */
static bool parse_hex_u16_prefix(const char *s, size_t len, uint16_t *out_val, size_t *out_consumed) {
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
            break;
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
    if (out_consumed != NULL) {
        *out_consumed = i;
    }
    return true;
}

static void apply_bt_event(bt_parser_state_t *st, uint16_t ev) {
    st->last_event = ev;

    if (ev & 0x0004U) {
        st->state       = BT_STATE_CONNECTED;
        st->uart_asleep = false;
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
        /* Stock @0x08013280: shallow UART idle/sniff flag — NEVER clobber CONNECTED! */
        st->uart_asleep = true;
        if (st->state != BT_STATE_CONNECTED) {
            st->state = BT_STATE_SLEEP;
        }
    } else if (ev & 0x0100U) {
        /* Stock @0x08013284: UART wake — clear idle flag, keep CONNECTED if connected! */
        st->uart_asleep = false;
        if (st->state == BT_STATE_SLEEP) {
            st->state = BT_STATE_IDLE;
        }
    } else if (ev & 0x0001U) {
        st->state       = BT_STATE_IDLE;
        st->uart_asleep = false;
    }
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

    bool matched = false;

    if (slice_equals(start, len, "OK")) {
        st->last_ok    = true;
        st->last_error = false;
        return true;
    }

    if (slice_equals(start, len, "ERROR")) {
        st->last_error = true;
        st->last_ok    = false;
        return true;
    }
    if (slice_starts_with(start, len, "ERROR:")) {
        /* Record error flag but continue scanning the remainder of the line in case
         * an async token like "+EVENT:0010" or "+LEDPAGE:02" was glued onto "ERROR:". */
        st->last_error = true;
        st->last_ok    = false;
        matched        = true;
    }

    if (slice_contains(start, len, "System is up")) {
        st->system_ready = true;
        st->uart_asleep  = false;
        st->state        = BT_STATE_IDLE;
        matched          = true;
    }

    /* Stock @0x080131e4..0x08013290: scan ALL "+EVENT:<hex>" occurrences in the line */
    const char *p   = start;
    const char *end = start + len;
    while (p < end) {
        const char *hit = find_slice(p, (size_t)(end - p), "+EVENT:");
        if (hit == NULL) {
            break;
        }
        const char *val_ptr  = hit + 7;
        uint16_t    ev       = 0;
        size_t      consumed = 0;
        if (parse_hex_u16_prefix(val_ptr, (size_t)(end - val_ptr), &ev, &consumed)) {
            apply_bt_event(st, ev);
            matched = true;
            p       = val_ptr + consumed;
        } else {
            p = val_ptr;
        }
    }

    /* Stock @0x08013296..0x080132b2: scan ALL "+LEDPAGE:<hex>" occurrences in the line */
    p = start;
    while (p < end) {
        const char *hit = find_slice(p, (size_t)(end - p), "+LEDPAGE:");
        if (hit == NULL) {
            break;
        }
        const char *val_ptr  = hit + 9;
        uint16_t    led      = 0;
        size_t      consumed = 0;
        if (parse_hex_u16_prefix(val_ptr, (size_t)(end - val_ptr), &led, &consumed)) {
            st->led_state = (uint8_t)(led & 0xFFU);
            matched       = true;
            p             = val_ptr + consumed;
        } else {
            p = val_ptr;
        }
    }

    /* AT+CONN? response contains "Disconnect" or "Connected" (check Disconnect first) */
    if (slice_contains(start, len, "Disconnect")) {
        st->state = BT_STATE_DISCONNECTED;
        matched   = true;
    } else if (slice_contains(start, len, "Connected")) {
        st->state       = BT_STATE_CONNECTED;
        st->uart_asleep = false;
        matched         = true;
    }

    /* Handle glued "OK+EVENT:..." or "ERROR+EVENT:..." prefixes */
    if (matched) {
        if (slice_starts_with(start, len, "OK")) {
            st->last_ok    = true;
            st->last_error = false;
        } else if (slice_starts_with(start, len, "ERROR")) {
            st->last_error = true;
            st->last_ok    = false;
        }
    }

    return matched;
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
