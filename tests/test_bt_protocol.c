// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "bt_protocol.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void test_encode_hid_keyboard(void) {
    uint8_t buf[32];

    /* Standard report with embedded 0x00 bytes (must be binary-safe, never NUL-truncated) */
    const uint8_t keys1[6] = {0x00, 0x04, 0x00, 0x1E, 0x00, 0x28};
    memset(buf, 0xAA, sizeof(buf));
    size_t n = bt_encode_hid_keyboard(buf, sizeof(buf), 0x02, keys1);
    assert(n == 18U);

    const uint8_t exp1[18] = {
        'A', 'T', '+', 'H', 'I', 'D', '=',
        0x08, 0x01, 0x02,
        0x00, 0x04, 0x00, 0x1E, 0x00, 0x28,
        '\r', '\n'
    };
    assert(memcmp(buf, exp1, 18U) == 0);
    assert(buf[18] == 0xAA); /* No out-of-bounds write */

    /* All-zero key release report */
    const uint8_t keys_zero[6] = {0, 0, 0, 0, 0, 0};
    n = bt_encode_hid_keyboard(buf, 18U, 0x00, keys_zero);
    assert(n == 18U);
    const uint8_t exp_zero[18] = {
        'A', 'T', '+', 'H', 'I', 'D', '=',
        0x08, 0x01, 0x00,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        '\r', '\n'
    };
    assert(memcmp(buf, exp_zero, 18U) == 0);

    /* NULL keys pointer zeroes the 6-key array */
    memset(buf, 0xFF, sizeof(buf));
    n = bt_encode_hid_keyboard(buf, sizeof(buf), 0x05, NULL);
    assert(n == 18U);
    assert(buf[9] == 0x05);
    for (size_t i = 10; i < 16; i++) {
        assert(buf[i] == 0x00);
    }

    /* Buffer-too-small and NULL output rejection */
    assert(bt_encode_hid_keyboard(NULL, 32U, 0x00, keys1) == 0U);
    assert(bt_encode_hid_keyboard(buf, 0U, 0x00, keys1) == 0U);
    assert(bt_encode_hid_keyboard(buf, 17U, 0x00, keys1) == 0U);
}

static void test_encode_hid_consumer(void) {
    uint8_t buf[32];

    /* 0x0223 (AC Home) -> little-endian 0x23, 0x02 */
    memset(buf, 0xBB, sizeof(buf));
    size_t n = bt_encode_hid_consumer(buf, sizeof(buf), 0x0223U);
    assert(n == 17U);
    const uint8_t exp1[17] = {
        'A', 'T', '+', 'H', 'I', 'D', '=',
        0x07, 0x02, 0x23, 0x02, 0x00, 0x00, 0x00, 0x00,
        '\r', '\n'
    };
    assert(memcmp(buf, exp1, 17U) == 0);
    assert(buf[17] == 0xBB);

    /* 0x00E9 (Volume Up) -> little-endian 0xE9, 0x00 */
    n = bt_encode_hid_consumer(buf, 17U, 0x00E9U);
    assert(n == 17U);
    const uint8_t exp2[17] = {
        'A', 'T', '+', 'H', 'I', 'D', '=',
        0x07, 0x02, 0xE9, 0x00, 0x00, 0x00, 0x00, 0x00,
        '\r', '\n'
    };
    assert(memcmp(buf, exp2, 17U) == 0);

    /* Release (0x0000) */
    n = bt_encode_hid_consumer(buf, sizeof(buf), 0x0000U);
    assert(n == 17U);
    assert(buf[9] == 0x00 && buf[10] == 0x00);

    /* Buffer-too-small and NULL output rejection */
    assert(bt_encode_hid_consumer(NULL, 32U, 0x00E9U) == 0U);
    assert(bt_encode_hid_consumer(buf, 0U, 0x00E9U) == 0U);
    assert(bt_encode_hid_consumer(buf, 16U, 0x00E9U) == 0U);
}

static void test_encode_hid_mouse(void) {
    uint8_t buf[32];

    /* Positive movement */
    memset(buf, 0xCC, sizeof(buf));
    size_t n = bt_encode_hid_mouse(buf, sizeof(buf), 0x01, 127, 42, 3, 1);
    assert(n == 18U);
    const uint8_t exp_pos[18] = {
        'A', 'T', '+', 'H', 'I', 'D', '=',
        0x08, 0x05, 0x01,
        0x7F, 0x00, /* x = +127 */
        0x2A, 0x00, /* y = +42  */
        0x03, 0x01, /* wheel=3, pan=1 */
        '\r', '\n'
    };
    assert(memcmp(buf, exp_pos, 18U) == 0);
    assert(buf[18] == 0xCC);

    /* Negative sign-extension: x = -1 -> 0xFF,0xFF; y = -128 -> 0x80,0xFF */
    n = bt_encode_hid_mouse(buf, 18U, 0x03, -1, -128, -1, -128);
    assert(n == 18U);
    const uint8_t exp_neg[18] = {
        'A', 'T', '+', 'H', 'I', 'D', '=',
        0x08, 0x05, 0x03,
        0xFF, 0xFF, /* x = -1 */
        0x80, 0xFF, /* y = -128 */
        0xFF, 0x80, /* wheel=-1, pan=-128 */
        '\r', '\n'
    };
    assert(memcmp(buf, exp_neg, 18U) == 0);

    /* Swap negative values: x = -128 -> 0x80,0xFF; y = -1 -> 0xFF,0xFF */
    n = bt_encode_hid_mouse(buf, sizeof(buf), 0x00, -128, -1, 0, 0);
    assert(n == 18U);
    assert(buf[10] == 0x80 && buf[11] == 0xFF);
    assert(buf[12] == 0xFF && buf[13] == 0xFF);

    /* Buffer-too-small and NULL output rejection */
    assert(bt_encode_hid_mouse(NULL, 32U, 0, 0, 0, 0, 0) == 0U);
    assert(bt_encode_hid_mouse(buf, 0U, 0, 0, 0, 0, 0) == 0U);
    assert(bt_encode_hid_mouse(buf, 17U, 0, 0, 0, 0, 0) == 0U);
}

static void test_encode_select_channel(void) {
    char buf[32];

    /* Invalid channels */
    assert(bt_encode_select_channel(buf, sizeof(buf), 0) == 0U);
    assert(bt_encode_select_channel(buf, sizeof(buf), 4) == 0U);
    assert(bt_encode_select_channel(buf, sizeof(buf), 255) == 0U);

    /* Valid channels 1, 2, 3 */
    assert(bt_encode_select_channel(buf, sizeof(buf), 1) == 15U);
    assert(strcmp(buf, "AT+KEYBOARD=1\r\n") == 0);

    assert(bt_encode_select_channel(buf, sizeof(buf), 2) == 15U);
    assert(strcmp(buf, "AT+KEYBOARD=2\r\n") == 0);

    assert(bt_encode_select_channel(buf, 16U, 3) == 15U);
    assert(strcmp(buf, "AT+KEYBOARD=3\r\n") == 0);

    /* Buffer-too-small (needs 16 including NUL) and NULL output */
    assert(bt_encode_select_channel(buf, 15U, 1) == 0U);
    assert(bt_encode_select_channel(NULL, 32U, 1) == 0U);
}

static void test_parser_feed_line(void) {
    bt_parser_state_t st;
    bt_parser_init(&st);
    assert(st.state == BT_STATE_IDLE);
    assert(!st.system_ready);
    assert(st.led_state == 0);
    assert(!st.last_ok && !st.last_error);

    /* System boot banner */
    assert(bt_parser_feed_line(&st, "System is up\r\n"));
    assert(st.system_ready);
    assert(st.state == BT_STATE_IDLE);

    /* +EVENT:<hex> state transitions for 01, 02, 04, 08, 10, 20, 40, 80, 100 */
    assert(bt_parser_feed_line(&st, "+EVENT:02\r\n"));
    assert(st.last_event == 0x02U && st.state == BT_STATE_PAIRING);

    assert(bt_parser_feed_line(&st, "+EVENT:04\r\n"));
    assert(st.last_event == 0x04U && st.state == BT_STATE_CONNECTED);

    assert(bt_parser_feed_line(&st, "+EVENT:08\r\n"));
    assert(st.last_event == 0x08U && st.state == BT_STATE_DISCONNECTED);

    assert(bt_parser_feed_line(&st, "+EVENT:04"));
    assert(st.state == BT_STATE_CONNECTED);

    assert(bt_parser_feed_line(&st, "+EVENT:10\r\n"));
    assert(st.last_event == 0x10U && st.state == BT_STATE_DISCONNECTED);

    /* +EVENT:20 while disconnected enters pairing/reconnecting */
    assert(bt_parser_feed_line(&st, "+EVENT:20\r\n"));
    assert(st.last_event == 0x20U && st.state == BT_STATE_PAIRING);

    /* Regression test (Audit C3-2): +EVENT:20 (bond update) while CONNECTED must NOT clobber CONNECTED */
    assert(bt_parser_feed_line(&st, "+EVENT:04\r\n"));
    assert(st.state == BT_STATE_CONNECTED);
    assert(bt_parser_feed_line(&st, "+EVENT:20\r\n"));
    assert(st.last_event == 0x20U && st.state == BT_STATE_CONNECTED);

    /* Regression test (Stock @0x08013280): +EVENT:40 / 80 / 100 are UART shallow-idle flags
     * and MUST NOT clobber BT_STATE_CONNECTED when already connected! */
    assert(bt_parser_feed_line(&st, "+EVENT:04\r\n"));
    assert(st.state == BT_STATE_CONNECTED && !st.uart_asleep);
    assert(bt_parser_feed_line(&st, "+EVENT:40\r\n"));
    assert(st.last_event == 0x40U && st.state == BT_STATE_CONNECTED && st.uart_asleep);
    assert(bt_parser_feed_line(&st, "+EVENT:100\r\n"));
    assert(st.last_event == 0x100U && st.state == BT_STATE_CONNECTED && !st.uart_asleep);

    /* When disconnected, +EVENT:40 / 80 enter BT_STATE_SLEEP and +EVENT:100 wakes to IDLE */
    assert(bt_parser_feed_line(&st, "+EVENT:10\r\n"));
    assert(st.state == BT_STATE_DISCONNECTED);
    assert(bt_parser_feed_line(&st, "+EVENT:40\r\n"));
    assert(st.last_event == 0x40U && st.state == BT_STATE_SLEEP && st.uart_asleep);
    assert(bt_parser_feed_line(&st, "+EVENT:100\r\n"));
    assert(st.last_event == 0x100U && st.state == BT_STATE_IDLE && !st.uart_asleep);
    assert(bt_parser_feed_line(&st, "+EVENT:80\r\n"));
    assert(st.last_event == 0x80U && st.state == BT_STATE_SLEEP && st.uart_asleep);

    /* Regression test (Stock @0x080131e4 strstr+sscanf): concatenated/suffixed pairing lines */
    assert(bt_parser_feed_line(&st, "+EVENT:02\r\n"));
    assert(st.state == BT_STATE_PAIRING);
    assert(bt_parser_feed_line(&st, "OK+EVENT:0004+LEDPAGE:02\r\n"));
    assert(st.state == BT_STATE_CONNECTED && st.last_event == 0x04U && st.led_state == 0x02U && st.last_ok);
    assert(bt_parser_feed_line(&st, "+EVENT:0002+EVENT:0004,1\r\n"));
    assert(st.state == BT_STATE_CONNECTED && st.last_event == 0x04U);

    assert(bt_parser_feed_line(&st, "+EVENT:01\r\n"));
    assert(st.last_event == 0x01U && st.state == BT_STATE_IDLE);

    /* +LEDPAGE:<hex> */
    assert(bt_parser_feed_line(&st, "+LEDPAGE:02\r\n"));
    assert(st.led_state == 0x02U);
    assert(bt_parser_feed_line(&st, "+LEDPAGE:07\r\n"));
    assert(st.led_state == 0x07U);
    assert(bt_parser_feed_line(&st, "+LEDPAGE:00\r\n"));
    assert(st.led_state == 0x00U);

    /* Connected / Disconnect responses */
    assert(bt_parser_feed_line(&st, "Connected\r\n"));
    assert(st.state == BT_STATE_CONNECTED);

    assert(bt_parser_feed_line(&st, "Disconnect\r\n"));
    assert(st.state == BT_STATE_DISCONNECTED);

    assert(bt_parser_feed_line(&st, "+CONN:Connected"));
    assert(st.state == BT_STATE_CONNECTED);

    assert(bt_parser_feed_line(&st, "+CONN:Disconnected"));
    assert(st.state == BT_STATE_DISCONNECTED);

    /* OK / ERROR */
    assert(bt_parser_feed_line(&st, "OK\r\n"));
    assert(st.last_ok && !st.last_error);

    assert(bt_parser_feed_line(&st, "ERROR\r\n"));
    assert(!st.last_ok && st.last_error);

    assert(bt_parser_feed_line(&st, "  OK  \n"));
    assert(st.last_ok && !st.last_error);

    assert(bt_parser_feed_line(&st, "ERROR:2\r\n"));
    assert(!st.last_ok && st.last_error);

    /* Regression test (M3): glued ERROR:+EVENT / ERROR:+LEDPAGE must NOT drop async events */
    assert(bt_parser_feed_line(&st, "+EVENT:0004\r\n"));
    assert(st.state == BT_STATE_CONNECTED);
    assert(bt_parser_feed_line(&st, "ERROR:+EVENT:0010+LEDPAGE:03\r\n"));
    assert(st.last_error && !st.last_ok);
    assert(st.state == BT_STATE_DISCONNECTED && st.last_event == 0x10U && st.led_state == 0x03U);

    /* Malformed, empty, and unknown lines must return false without clobbering state */
    bt_conn_state_t saved_state = st.state;
    uint8_t         saved_led   = st.led_state;
    uint16_t        saved_ev    = st.last_event;

    assert(!bt_parser_feed_line(NULL, "OK"));
    assert(!bt_parser_feed_line(&st, NULL));
    assert(!bt_parser_feed_line(&st, ""));
    assert(!bt_parser_feed_line(&st, "   \r\n\t "));
    assert(!bt_parser_feed_line(&st, "+EVENT:"));
    assert(!bt_parser_feed_line(&st, "+EVENT:ZZZZ"));
    assert(!bt_parser_feed_line(&st, "+EVENT:10000"));
    assert(!bt_parser_feed_line(&st, "+LEDPAGE:"));
    assert(!bt_parser_feed_line(&st, "+LEDPAGE:GG"));
    assert(!bt_parser_feed_line(&st, "RANDOM GARBAGE LINE"));

    assert(st.state == saved_state);
    assert(st.led_state == saved_led);
    assert(st.last_event == saved_ev);
}

int main(void) {
    test_encode_hid_keyboard();
    test_encode_hid_consumer();
    test_encode_hid_mouse();
    test_encode_select_channel();
    test_parser_feed_line();
    printf("test_bt_protocol: ALL TESTS PASSED\n");
    return 0;
}
