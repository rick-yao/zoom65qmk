// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "bt_uart.h"
#include "mock_env.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* QMK custom Bluetooth driver interface implemented by bt_uart.c */
void    bluetooth_init(void);
void    bluetooth_task(void);
bool    bluetooth_is_connected(void);
bool    bluetooth_can_send_nkro(void);
uint8_t bluetooth_keyboard_leds(void);
void    bluetooth_send_keyboard(report_keyboard_t *report);
void    bluetooth_send_nkro(report_nkro_t *report);
void    bluetooth_send_mouse(report_mouse_t *report);
void    bluetooth_send_consumer(uint16_t usage);
void    bluetooth_send_system(uint16_t usage);
void    bluetooth_send_raw_hid(uint8_t *data, uint8_t length);

static bool tx_equals_str(const char *expected) {
    size_t len = strlen(expected);
    return g_mock.uart_tx_len == len && memcmp(g_mock.uart_tx, expected, len) == 0;
}

static bool tx_equals_bytes(const uint8_t *expected, size_t len) {
    return g_mock.uart_tx_len == len && memcmp(g_mock.uart_tx, expected, len) == 0;
}

/* Helper: run a clean bluetooth_init() + fast-path AT init sequence to BT_INIT_DONE.
 * If conn_resp is non-NULL (e.g. "Connected\r\n" or "Disconnect\r\n"), feed it before OK
 * on the final AT+CONN? step. */
static void init_to_done(const char *conn_resp) {
    mock_reset();
    bluetooth_init();

    /* Trigger early boot completion via "System is up" */
    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    assert(tx_equals_str("AT\r\n"));

    static const char *const expected_cmds[6] = {
        "AT+NAME=Zoom65 V2 OpenQMK\r\n",
        "AT+VIDPID=1EA8CCBB\r\n",
        "AT+AUTOIDLE=DISABLE\r\n",
        "AT+AUTOEVENT=ENABLE\r\n",
        "AT+EVENT=00FF\r\n",
        "AT+CONN?\r\n",
    };

    for (size_t i = 0; i < 6; i++) {
        mock_uart_clear_tx();
        mock_uart_push_rx_str("OK\r\n");
        mock_advance_ms(40);
        bluetooth_task(); /* finishes current step */
        assert(g_mock.uart_tx_len == 0);
        bluetooth_task(); /* sends next step */
        assert(tx_equals_str(expected_cmds[i]));
    }

    mock_uart_clear_tx();
    if (conn_resp != NULL) {
        mock_uart_push_rx_str(conn_resp);
    }
    mock_uart_push_rx_str("OK\r\n");
    mock_advance_ms(40);
    bluetooth_task(); /* transitions BT_INIT_QUERY_CONN -> BT_INIT_DONE */
}

/* 1. bluetooth_init(): locked GPIO setup, SD2 115200 baud, PC2 wake pulse LOW 10ms -> HIGH 10ms */
static void test_init_gpio_uart_and_wake_pulse(void) {
    mock_reset();
    g_mock.record_pin_events = true;

    bluetooth_init();

    assert(g_mock.lock_depth == 0);
    assert(g_mock.lock_calls >= 1);

    assert(g_mock.pin_mode[C2] == PAL_MODE_OUTPUT_PUSHPULL);
    assert(g_mock.pin_level[C2] == 1U);
    assert(g_mock.pin_mode[A2] == PAL_MODE_AT32_MUX_PUSHPULL);
    assert(g_mock.pin_mode[A3] == PAL_MODE_INPUT_PULLUP);

    assert(g_mock.sd_started);
    assert(g_mock.sd_baud == 115200U);

    /* PC2 sequence: HIGH @0ms (init), LOW @0ms (wake start), HIGH @10ms (wake release), then wait 10ms */
    assert(g_mock.pin_event_count == 3U);
    assert(g_mock.pin_events[0].pin == C2 && g_mock.pin_events[0].level == 1U && g_mock.pin_events[0].time_ms == 0U);
    assert(g_mock.pin_events[1].pin == C2 && g_mock.pin_events[1].level == 0U && g_mock.pin_events[1].time_ms == 0U);
    assert(g_mock.pin_events[2].pin == C2 && g_mock.pin_events[2].level == 1U && g_mock.pin_events[2].time_ms == 10U);
    assert(g_mock.total_wait_ms == 20U);
    assert(g_mock.now_ms == 20U);

    assert(bt_uart_get_channel() == 1U);
    assert(bt_uart_get_state() == BT_STATE_IDLE);
    assert(!bluetooth_is_connected());
    assert(g_mock.uart_tx_len == 0U);
}

/* 2. Early "System is up" advances init immediately */
static void test_init_early_system_is_up(void) {
    mock_reset();
    bluetooth_init();

    mock_advance_ms(100);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U); /* still waiting for boot */

    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    assert(tx_equals_str("AT\r\n"));
}

/* 3. Boot wait timeout at exactly 1500 ms advances init */
static void test_init_boot_wait_timeout_1500ms(void) {
    mock_reset();
    bluetooth_init();

    mock_advance_ms(1499);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);

    mock_advance_ms(1);
    bluetooth_task();
    assert(tx_equals_str("AT\r\n"));
}

/* 4. AT retry up to 3 times on timeout/ERROR, step min/max timing, full 6-command init sequence */
static void test_init_at_retries_and_full_sequence(void) {
    mock_reset();
    bluetooth_init();

    /* Boot timeout -> sends initial AT (attempt 0) */
    mock_advance_ms(1500);
    bluetooth_task();
    assert(tx_equals_str("AT\r\n"));

    /* Retry 1 via 150ms timeout */
    mock_uart_clear_tx();
    mock_advance_ms(149);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);
    mock_advance_ms(1);
    bluetooth_task(); /* marks retry 1 */
    assert(g_mock.uart_tx_len == 0U);
    bluetooth_task(); /* transmits retry 1 */
    assert(tx_equals_str("AT\r\n"));

    /* Retry 2 via ERROR response after min step delay (40ms) */
    mock_uart_clear_tx();
    mock_uart_push_rx_str("ERROR\r\n");
    mock_advance_ms(39);
    bluetooth_task(); /* < 40ms, must not advance yet */
    assert(g_mock.uart_tx_len == 0U);
    mock_advance_ms(1);
    bluetooth_task(); /* acked ERROR, retries -> 2 */
    assert(g_mock.uart_tx_len == 0U);
    bluetooth_task(); /* transmits retry 2 */
    assert(tx_equals_str("AT\r\n"));

    /* Retry 3 via 150ms timeout */
    mock_uart_clear_tx();
    mock_advance_ms(150);
    bluetooth_task(); /* retries -> 3 */
    bluetooth_task(); /* transmits retry 3 (4th AT total) */
    assert(tx_equals_str("AT\r\n"));

    /* After 3 retries exhausted, 150ms timeout advances to AT+NAME */
    mock_uart_clear_tx();
    mock_advance_ms(150);
    bluetooth_task(); /* advances BT_INIT_AT -> BT_INIT_NAME */
    assert(g_mock.uart_tx_len == 0U);
    bluetooth_task();
    assert(tx_equals_str("AT+NAME=Zoom65 V2 OpenQMK\r\n"));

    /* Verify OK before 40ms waits until 40ms to advance */
    mock_uart_clear_tx();
    mock_uart_push_rx_str("OK\r\n");
    mock_advance_ms(39);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);
    mock_advance_ms(1);
    bluetooth_task();
    bluetooth_task();
    assert(tx_equals_str("AT+VIDPID=1EA8CCBB\r\n"));

    /* Advance remaining steps via OK + 40ms */
    mock_uart_clear_tx();
    mock_uart_push_rx_str("OK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    bluetooth_task();
    assert(tx_equals_str("AT+AUTOIDLE=DISABLE\r\n"));

    mock_uart_clear_tx();
    mock_uart_push_rx_str("OK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    bluetooth_task();
    assert(tx_equals_str("AT+AUTOEVENT=ENABLE\r\n"));

    mock_uart_clear_tx();
    mock_uart_push_rx_str("OK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    bluetooth_task();
    assert(tx_equals_str("AT+EVENT=00FF\r\n"));

    mock_uart_clear_tx();
    mock_uart_push_rx_str("OK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    bluetooth_task();
    assert(tx_equals_str("AT+CONN?\r\n"));

    /* Final step times out cleanly at 150ms -> BT_INIT_DONE */
    mock_uart_clear_tx();
    mock_advance_ms(150);
    bluetooth_task();
    mock_advance_ms(500);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);
}

/* 5. Unexpected late "System is up" after BT_INIT_DONE automatically re-runs AT init sequence */
static void test_late_system_is_up_retriggers_init(void) {
    init_to_done("Connected\r\n");
    assert(bluetooth_is_connected());

    /* Ordinary RX line must NOT re-trigger init */
    mock_uart_clear_tx();
    mock_uart_push_rx_str("+LEDPAGE:02\r\n");
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);
    assert(bluetooth_is_connected());
    assert(bluetooth_keyboard_leds() == 0x02U);

    /* Unexpected late module reboot banner */
    mock_uart_clear_tx();
    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    assert(!bluetooth_is_connected());
    assert(bt_uart_get_state() == BT_STATE_IDLE);
    assert(tx_equals_str("AT\r\n"));

    /* Walk through entire re-init sequence to confirm all commands re-sent */
    static const char *const cmds[6] = {
        "AT+NAME=Zoom65 V2 OpenQMK\r\n",
        "AT+VIDPID=1EA8CCBB\r\n",
        "AT+AUTOIDLE=DISABLE\r\n",
        "AT+AUTOEVENT=ENABLE\r\n",
        "AT+EVENT=00FF\r\n",
        "AT+CONN?\r\n",
    };
    for (size_t i = 0; i < 6; i++) {
        mock_uart_clear_tx();
        mock_uart_push_rx_str("OK\r\n");
        mock_advance_ms(40);
        bluetooth_task();
        bluetooth_task();
        assert(tx_equals_str(cmds[i]));
    }

    mock_uart_clear_tx();
    mock_uart_push_rx_str("Connected\r\nOK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    assert(bluetooth_is_connected());
}

/* 6. Pending select_and_connect during init executes ONLY after BT_INIT_DONE */
static void test_pending_connect_during_init(void) {
    mock_reset();
    bluetooth_init();

    /* User presses BT2 connect during boot wait */
    bt_uart_select_and_connect(2);
    assert(g_mock.uart_tx_len == 0U);
    assert(bt_uart_get_channel() == 1U); /* not applied yet */

    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    assert(tx_equals_str("AT\r\n"));

    static const char *const cmds[6] = {
        "AT+NAME=Zoom65 V2 OpenQMK\r\n",
        "AT+VIDPID=1EA8CCBB\r\n",
        "AT+AUTOIDLE=DISABLE\r\n",
        "AT+AUTOEVENT=ENABLE\r\n",
        "AT+EVENT=00FF\r\n",
        "AT+CONN?\r\n",
    };
    for (size_t i = 0; i < 6; i++) {
        mock_uart_clear_tx();
        mock_uart_push_rx_str("OK\r\n");
        mock_advance_ms(40);
        bluetooth_task();
        assert(g_mock.uart_tx_len == 0U); /* never interleaved */
        bluetooth_task();
        assert(tx_equals_str(cmds[i]));
    }

    /* Finishing AT+CONN? immediately fires pending AT+KEYBOARD=2 */
    mock_uart_clear_tx();
    mock_uart_push_rx_str("OK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    assert(bt_uart_get_channel() == 2U);
    assert(tx_equals_str("AT+KEYBOARD=2\r\n"));

    /* 40 ms later fires AT+CONN=3 */
    mock_uart_clear_tx();
    mock_advance_ms(39);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);
    mock_advance_ms(1);
    bluetooth_task();
    assert(tx_equals_str("AT+CONN=3\r\n"));
}

/* 7. Pending start_pairing during init overrides earlier pending connect and runs after BT_INIT_DONE */
static void test_pending_pairing_during_init(void) {
    mock_reset();
    bluetooth_init();

    /* Request boot reconnect + connect ch2, then pair ch3 during init */
    bt_uart_request_boot_reconnect();
    bt_uart_select_and_connect(2);
    bt_uart_start_pairing(3);
    assert(g_mock.uart_tx_len == 0U);

    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    assert(tx_equals_str("AT\r\n"));

    for (size_t i = 0; i < 6; i++) {
        mock_uart_clear_tx();
        mock_uart_push_rx_str("OK\r\n");
        mock_advance_ms(40);
        bluetooth_task();
        assert(g_mock.uart_tx_len == 0U);
        bluetooth_task();
    }

    /* Final step transitions to BT_INIT_DONE and fires pairing on channel 3 */
    mock_uart_clear_tx();
    mock_uart_push_rx_str("Disconnect\r\nOK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    assert(bt_uart_get_channel() == 3U);
    assert(bt_uart_get_state() == BT_STATE_PAIRING);
    assert(tx_equals_str("AT+KEYBOARD=3\r\n"));

    mock_uart_clear_tx();
    mock_advance_ms(40);
    bluetooth_task();
    assert(tx_equals_str("AT+DISCOVER=2\r\n"));
}

/* 8. Boot reconnect runs when disconnected after init, skipped when already Connected */
static void test_boot_reconnect_disconnected_vs_connected(void) {
    /* Case A: Disconnected after AT+CONN? -> triggers AT+KEYBOARD=1 + 40ms + AT+CONN=3 */
    mock_reset();
    bluetooth_init();
    bt_uart_request_boot_reconnect();
    assert(g_mock.uart_tx_len == 0U);

    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    for (size_t i = 0; i < 6; i++) {
        mock_uart_clear_tx();
        mock_uart_push_rx_str("OK\r\n");
        mock_advance_ms(40);
        bluetooth_task();
        bluetooth_task();
    }
    mock_uart_clear_tx();
    mock_uart_push_rx_str("Disconnect\r\nOK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    assert(tx_equals_str("AT+KEYBOARD=1\r\n"));

    mock_uart_clear_tx();
    mock_advance_ms(40);
    bluetooth_task();
    assert(tx_equals_str("AT+CONN=3\r\n"));

    /* Case B: Already Connected after AT+CONN? -> skipped completely */
    mock_reset();
    bluetooth_init();
    bt_uart_request_boot_reconnect();

    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    for (size_t i = 0; i < 6; i++) {
        mock_uart_clear_tx();
        mock_uart_push_rx_str("OK\r\n");
        mock_advance_ms(40);
        bluetooth_task();
        bluetooth_task();
    }
    mock_uart_clear_tx();
    mock_uart_push_rx_str("Connected\r\nOK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    assert(bluetooth_is_connected());
    assert(g_mock.uart_tx_len == 0U);
    mock_advance_ms(100);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);

    /* Case C: Requested AFTER BT_INIT_DONE when disconnected -> runs immediately */
    init_to_done("Disconnect\r\n");
    mock_uart_clear_tx();
    bt_uart_request_boot_reconnect();
    assert(tx_equals_str("AT+KEYBOARD=1\r\n"));
    mock_uart_clear_tx();
    mock_advance_ms(40);
    bluetooth_task();
    assert(tx_equals_str("AT+CONN=3\r\n"));
}

/* 9. HID gating across init, idle, disconnected, pairing, sleep, and connected states */
static void test_hid_gating_all_states(void) {
    report_keyboard_t kb = {.mods = 0x02, .reserved = 0x00, .keys = {0x04, 0x05, 0, 0, 0, 0}};
    report_mouse_t    ms = {.buttons = 0x01, .x = 10, .y = -5, .v = 1, .h = -1};
    report_nkro_t     nk = {0};

    /* During init (even if +EVENT:0004 arrives before BT_INIT_DONE!) */
    mock_reset();
    bluetooth_init();
    mock_uart_push_rx_str("+EVENT:0004\r\n");
    bluetooth_task();
    assert(bluetooth_is_connected());
    mock_uart_clear_tx();
    bluetooth_send_keyboard(&kb);
    bluetooth_send_mouse(&ms);
    bluetooth_send_consumer(0x00E9U);
    assert(g_mock.uart_tx_len == 0U);

    /* After init in IDLE */
    init_to_done(NULL);
    assert(bt_uart_get_state() == BT_STATE_IDLE);
    mock_uart_clear_tx();
    bluetooth_send_keyboard(&kb);
    bluetooth_send_mouse(&ms);
    bluetooth_send_consumer(0x00E9U);
    assert(g_mock.uart_tx_len == 0U);

    /* DISCONNECTED */
    init_to_done("Disconnect\r\n");
    assert(bt_uart_get_state() == BT_STATE_DISCONNECTED);
    mock_uart_clear_tx();
    bluetooth_send_keyboard(&kb);
    bluetooth_send_mouse(&ms);
    bluetooth_send_consumer(0x00E9U);
    assert(g_mock.uart_tx_len == 0U);

    /* PAIRING */
    bt_uart_start_pairing(1);
    assert(bt_uart_get_state() == BT_STATE_PAIRING);
    mock_uart_clear_tx();
    bluetooth_send_keyboard(&kb);
    bluetooth_send_mouse(&ms);
    bluetooth_send_consumer(0x00E9U);
    assert(g_mock.uart_tx_len == 0U);

    /* SLEEP */
    mock_uart_push_rx_str("+EVENT:0040\r\n");
    bluetooth_task();
    assert(bt_uart_get_state() == BT_STATE_SLEEP);
    mock_uart_clear_tx();
    bluetooth_send_keyboard(&kb);
    bluetooth_send_mouse(&ms);
    bluetooth_send_consumer(0x00E9U);
    assert(g_mock.uart_tx_len == 0U);

    /* CONNECTED: NKRO/system stubs and NULL reports emit 0 bytes */
    mock_uart_push_rx_str("+EVENT:0004\r\n");
    bluetooth_task();
    assert(bluetooth_is_connected());
    mock_uart_clear_tx();
    bluetooth_send_keyboard(NULL);
    bluetooth_send_mouse(NULL);
    bluetooth_send_nkro(&nk);
    bluetooth_send_system(0x0081U);
    assert(g_mock.uart_tx_len == 0U);
}

/* 10. Exact binary AT+HID= frames for keyboard, mouse (with int16_t clamping), and consumer */
static void test_hid_binary_frames_and_mouse_clamping(void) {
    init_to_done("Connected\r\n");
    assert(bluetooth_is_connected());

    /* Keyboard frame (18 bytes) */
    mock_uart_clear_tx();
    report_keyboard_t kb = {.mods = 0x05, .reserved = 0xAA, .keys = {0x04, 0x05, 0x06, 0x07, 0x08, 0x09}};
    bluetooth_send_keyboard(&kb);
    const uint8_t exp_kb[18] = {
        'A', 'T', '+', 'H', 'I', 'D', '=',
        0x08, 0x01, 0x05, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09,
        '\r', '\n',
    };
    assert(tx_equals_bytes(exp_kb, sizeof(exp_kb)));

    /* Mouse frame with int16_t clamping: -500 -> -128 (0xFF80), +500 -> +127 (0x007F) */
    mock_uart_clear_tx();
    report_mouse_t ms_clamp = {.buttons = 0x07, .x = -500, .y = 500, .v = -300, .h = 300};
    bluetooth_send_mouse(&ms_clamp);
    const uint8_t exp_ms_clamp[18] = {
        'A', 'T', '+', 'H', 'I', 'D', '=',
        0x08, 0x05, 0x07,
        0x80, 0xFF, /* x = -128 sign-extended to int16_t LE */
        0x7F, 0x00, /* y = +127 sign-extended to int16_t LE */
        0x80,       /* v = -128 */
        0x7F,       /* h = +127 */
        '\r', '\n',
    };
    assert(tx_equals_bytes(exp_ms_clamp, sizeof(exp_ms_clamp)));

    /* Mouse frame with in-range values */
    mock_uart_clear_tx();
    report_mouse_t ms_norm = {.buttons = 0x02, .x = -10, .y = 25, .v = -1, .h = 2};
    bluetooth_send_mouse(&ms_norm);
    const uint8_t exp_ms_norm[18] = {
        'A', 'T', '+', 'H', 'I', 'D', '=',
        0x08, 0x05, 0x02,
        0xF6, 0xFF, /* -10 */
        0x19, 0x00, /* +25 */
        0xFF,       /* -1 */
        0x02,       /* +2 */
        '\r', '\n',
    };
    assert(tx_equals_bytes(exp_ms_norm, sizeof(exp_ms_norm)));

    /* Consumer frame (17 bytes): Volume Up 0x00E9, Play/Pause 0x00CD */
    mock_uart_clear_tx();
    bluetooth_send_consumer(0x0192U);
    const uint8_t exp_cons[17] = {
        'A', 'T', '+', 'H', 'I', 'D', '=',
        0x07, 0x02, 0x92, 0x01, 0x00, 0x00, 0x00, 0x00,
        '\r', '\n',
    };
    assert(tx_equals_bytes(exp_cons, sizeof(exp_cons)));
}

/* 11. bluetooth_can_send_nkro() and bluetooth_keyboard_leds() via +LEDPAGE:<hex> */
static void test_nkro_and_keyboard_leds(void) {
    init_to_done("Connected\r\n");

    assert(!bluetooth_can_send_nkro());
    assert(bluetooth_keyboard_leds() == 0x00U);

    mock_uart_push_rx_str("+LEDPAGE:02\r\n");
    bluetooth_task();
    assert(bluetooth_keyboard_leds() == 0x02U);

    mock_uart_push_rx_str("+LEDPAGE:0x1F\r\n");
    bluetooth_task();
    assert(bluetooth_keyboard_leds() == 0x1FU);

    mock_uart_push_rx_str("+LEDPAGE:00\r\n");
    bluetooth_task();
    assert(bluetooth_keyboard_leds() == 0x00U);
}

/* 12. bluetooth_send_raw_hid() forwards to USB driver only when USBD1.state == USB_ACTIVE */
static void test_raw_hid_usb_forwarding(void) {
    init_to_done("Connected\r\n");

    uint8_t payload[32];
    for (uint8_t i = 0; i < 32; i++) {
        payload[i] = (uint8_t)(0xA0U + i);
    }

    /* Dropped when USB_READY, USB_SUSPENDED, USB_STOP, USB_SELECTED */
    USBD1.state = USB_READY;
    bluetooth_send_raw_hid(payload, sizeof(payload));
    assert(g_mock.raw_hid_send_count == 0U);

    USBD1.state = USB_SUSPENDED;
    bluetooth_send_raw_hid(payload, sizeof(payload));
    assert(g_mock.raw_hid_send_count == 0U);

    USBD1.state = USB_STOP;
    bluetooth_send_raw_hid(payload, sizeof(payload));
    assert(g_mock.raw_hid_send_count == 0U);

    USBD1.state = USB_SELECTED;
    bluetooth_send_raw_hid(payload, sizeof(payload));
    assert(g_mock.raw_hid_send_count == 0U);

    /* Forwarded when USB_ACTIVE */
    USBD1.state = USB_ACTIVE;
    bluetooth_send_raw_hid(payload, sizeof(payload));
    assert(g_mock.raw_hid_send_count == 1U);
    assert(g_mock.raw_hid_last_len == sizeof(payload));
    assert(memcmp(g_mock.raw_hid_last, payload, sizeof(payload)) == 0);
}

/* 13. bt_uart_enter_deepsleep(): immediate AT+DISCONN, 800ms delay, then AT+DEEPSLEEP + BT_STATE_SLEEP */
static void test_enter_deepsleep_sequence(void) {
    init_to_done("Connected\r\n");
    mock_uart_clear_tx();

    bt_uart_enter_deepsleep();
    assert(tx_equals_str("AT+DISCONN\r\n"));
    assert(bt_uart_get_state() == BT_STATE_DISCONNECTED);

    mock_uart_clear_tx();
    mock_advance_ms(799);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);
    assert(bt_uart_get_state() == BT_STATE_DISCONNECTED);

    mock_advance_ms(1);
    bluetooth_task();
    assert(tx_equals_str("AT+DEEPSLEEP\r\n"));
    assert(bt_uart_get_state() == BT_STATE_SLEEP);
    assert(!bluetooth_is_connected());
}

/* 14. Non-blocking wake from BT_STATE_SLEEP for connect: 0 wait_ms, PC2 LOW -> +10ms HIGH -> +250ms KEYBOARD -> +40ms CONN */
static void test_nonblocking_wake_from_sleep_connect(void) {
    init_to_done("Connected\r\n");

    /* Put module into BT_STATE_SLEEP */
    bt_uart_enter_deepsleep();
    mock_advance_ms(800);
    bluetooth_task();
    assert(bt_uart_get_state() == BT_STATE_SLEEP);

    mock_uart_clear_tx();
    uint32_t wait_before     = g_mock.total_wait_ms;
    uint32_t t0              = g_mock.now_ms;
    g_mock.pin_event_count   = 0U;
    g_mock.record_pin_events = true;

    bt_uart_select_and_connect(2);

    /* ZERO blocking wait_ms() stall; PC2 immediately LOW; no UART TX yet */
    assert(g_mock.total_wait_ms == wait_before);
    assert(g_mock.pin_level[C2] == 0U);
    assert(g_mock.uart_tx_len == 0U);
    assert(bt_uart_get_channel() == 2U);
    assert(bt_uart_get_state() == BT_STATE_IDLE);

    /* +9 ms: PC2 still LOW */
    mock_advance_ms(9);
    bluetooth_task();
    assert(g_mock.pin_level[C2] == 0U);
    assert(g_mock.uart_tx_len == 0U);

    /* +10 ms: PC2 raised HIGH */
    mock_advance_ms(1);
    bluetooth_task();
    assert(g_mock.pin_level[C2] == 1U);
    assert(g_mock.uart_tx_len == 0U);
    assert(g_mock.pin_event_count == 2U);
    assert(g_mock.pin_events[0].pin == C2 && g_mock.pin_events[0].level == 0U && g_mock.pin_events[0].time_ms == t0);
    assert(g_mock.pin_events[1].pin == C2 && g_mock.pin_events[1].level == 1U && g_mock.pin_events[1].time_ms == t0 + 10U);

    /* +249 ms after HIGH: still settling */
    mock_advance_ms(249);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);

    /* +250 ms after HIGH: sends AT+KEYBOARD=2 */
    mock_advance_ms(1);
    bluetooth_task();
    assert(tx_equals_str("AT+KEYBOARD=2\r\n"));

    /* +39 ms after KEYBOARD: not yet */
    mock_uart_clear_tx();
    mock_advance_ms(39);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);

    /* +40 ms after KEYBOARD: sends AT+CONN=3 */
    mock_advance_ms(1);
    bluetooth_task();
    assert(tx_equals_str("AT+CONN=3\r\n"));

    /* Confirmed ZERO wait_ms() calls during entire wake sequence */
    assert(g_mock.total_wait_ms == wait_before);
}

/* 15. Non-blocking wake from BT_STATE_SLEEP for pairing: 0 wait_ms, PC2 LOW -> +10ms HIGH -> +250ms KEYBOARD -> +40ms DISCOVER */
static void test_nonblocking_wake_from_sleep_pairing(void) {
    init_to_done("Disconnect\r\n");

    mock_uart_push_rx_str("+EVENT:0080\r\n");
    bluetooth_task();
    assert(bt_uart_get_state() == BT_STATE_SLEEP);

    mock_uart_clear_tx();
    uint32_t wait_before = g_mock.total_wait_ms;

    bt_uart_start_pairing(3);

    assert(g_mock.total_wait_ms == wait_before);
    assert(g_mock.pin_level[C2] == 0U);
    assert(g_mock.uart_tx_len == 0U);
    assert(bt_uart_get_channel() == 3U);
    assert(bt_uart_get_state() == BT_STATE_PAIRING);

    mock_advance_ms(10);
    bluetooth_task();
    assert(g_mock.pin_level[C2] == 1U);
    assert(g_mock.uart_tx_len == 0U);

    mock_advance_ms(250);
    bluetooth_task();
    assert(tx_equals_str("AT+KEYBOARD=3\r\n"));

    mock_uart_clear_tx();
    mock_advance_ms(40);
    bluetooth_task();
    assert(tx_equals_str("AT+DISCOVER=2\r\n"));

    assert(g_mock.total_wait_ms == wait_before);
}

/* 16. Awake connect & pairing skip PC2 wake pulse and use immediate KEYBOARD + 40ms follow-up */
static void test_awake_connect_and_pairing(void) {
    init_to_done("Disconnect\r\n");
    mock_uart_clear_tx();

    bt_uart_select_and_connect(2);
    assert(g_mock.pin_level[C2] == 1U);
    assert(tx_equals_str("AT+KEYBOARD=2\r\n"));
    mock_uart_clear_tx();
    mock_advance_ms(40);
    bluetooth_task();
    assert(tx_equals_str("AT+CONN=3\r\n"));

    mock_uart_clear_tx();
    bt_uart_start_pairing(1);
    assert(g_mock.pin_level[C2] == 1U);
    assert(bt_uart_get_state() == BT_STATE_PAIRING);
    assert(tx_equals_str("AT+KEYBOARD=1\r\n"));
    mock_uart_clear_tx();
    mock_advance_ms(40);
    bluetooth_task();
    assert(tx_equals_str("AT+DISCOVER=2\r\n"));
}

/* 17. bt_uart_disconnect() cancels pending deferred commands and sends AT+DISCONN */
static void test_disconnect_cancels_deferred(void) {
    init_to_done("Connected\r\n");

    /* Schedule deferred deepsleep, then cancel with disconnect */
    bt_uart_enter_deepsleep();
    mock_uart_clear_tx();
    bt_uart_disconnect();
    assert(tx_equals_str("AT+DISCONN\r\n"));
    assert(bt_uart_get_state() == BT_STATE_DISCONNECTED);

    mock_uart_clear_tx();
    mock_advance_ms(2000);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);
    assert(bt_uart_get_state() == BT_STATE_DISCONNECTED);

    /* Also schedule deferred connect, then cancel with disconnect */
    bt_uart_select_and_connect(2);
    mock_uart_clear_tx();
    bt_uart_disconnect();
    assert(tx_equals_str("AT+DISCONN\r\n"));

    mock_uart_clear_tx();
    mock_advance_ms(500);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);
}

/* 18. Invalid channel rejection (0, 4, 255) during init and after init */
static void test_invalid_channel_rejection(void) {
    /* During init */
    mock_reset();
    bluetooth_init();
    const uint8_t bad_channels[3] = {0U, 4U, 255U};
    for (size_t i = 0; i < 3; i++) {
        bt_uart_select_and_connect(bad_channels[i]);
        bt_uart_start_pairing(bad_channels[i]);
    }
    assert(bt_uart_get_channel() == 1U);
    assert(bt_uart_get_state() == BT_STATE_IDLE);

    /* After init */
    init_to_done("Connected\r\n");
    mock_uart_clear_tx();
    for (size_t i = 0; i < 3; i++) {
        bt_uart_select_and_connect(bad_channels[i]);
        bt_uart_start_pairing(bad_channels[i]);
    }
    assert(g_mock.uart_tx_len == 0U);
    assert(bt_uart_get_channel() == 1U);
    assert(bt_uart_get_state() == BT_STATE_CONNECTED);

    mock_advance_ms(500);
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);
}

/* 19. RX drain edge cases: Q_TIMEOUT (-1), Q_RESET (-2), oversized >64B line recovery, >128B chunking */
static void test_rx_drain_edge_cases(void) {
    init_to_done("Disconnect\r\n");
    assert(!bluetooth_is_connected());

    /* Q_TIMEOUT and Q_RESET mid-stream break cleanly without corrupting partial buffer */
    mock_uart_push_rx_msg(Q_TIMEOUT);
    mock_uart_push_rx_msg(Q_RESET);
    mock_uart_push_rx_str("+LEDP");
    mock_uart_push_rx_msg(Q_RESET);
    mock_uart_push_rx_str("AGE:07\r\n");

    bluetooth_task(); /* sees Q_TIMEOUT, breaks */
    assert(bluetooth_keyboard_leds() == 0x00U);
    bluetooth_task(); /* sees Q_RESET, breaks */
    assert(bluetooth_keyboard_leds() == 0x00U);
    bluetooth_task(); /* reads "+LEDP", hits Q_RESET, breaks keeping partial line */
    assert(bluetooth_keyboard_leds() == 0x00U);
    bluetooth_task(); /* reads "AGE:07\r\n" -> completes "+LEDPAGE:07" */
    assert(bluetooth_keyboard_leds() == 0x07U);

    /* Oversized >128-byte line (even containing "Connected") must be dropped cleanly
     * without buffer overflow and without corrupting the subsequent valid line! */
    char long_line[160];
    memset(long_line, 'X', 134);
    memcpy(long_line + 10, "Connected", 9);
    long_line[134] = '\r';
    long_line[135] = '\n';
    long_line[136] = '\0';
    mock_uart_push_rx_str(long_line);
    mock_uart_push_rx_str("+LEDPAGE:05\r\n");
    bluetooth_task(); /* drains first 128 bytes */
    bluetooth_task(); /* finishes oversized line + parses +LEDPAGE:05 */
    assert(!bluetooth_is_connected()); /* oversized line with "Connected" was dropped */
    assert(bluetooth_keyboard_leds() == 0x05U); /* subsequent valid line parsed cleanly */

    /* Exact boundary: 127-byte valid line fits in 128-byte buffer (127 chars + NUL) */
    char exact_line[132];
    memset(exact_line, ' ', 118);
    memcpy(exact_line + 118, "Connected", 9); /* total = 127 chars */
    exact_line[127] = '\n';
    exact_line[128] = '\0';
    mock_uart_push_rx_str(exact_line);
    bluetooth_task();
    assert(bluetooth_is_connected());

    /* Regression test: self-healing AT+CONN? probe when fresh pairing drops +EVENT:0004 */
    bt_uart_start_pairing(1);
    mock_advance_ms(40);
    bluetooth_task(); /* sends AT+DISCOVER=2 */
    mock_uart_clear_tx();
    report_keyboard_t kb_probe = {.mods = 0x00, .reserved = 0x00, .keys = {0x04, 0, 0, 0, 0, 0}};
    mock_advance_ms(1600);
    bluetooth_send_keyboard(&kb_probe);
    assert(tx_equals_str("AT+CONN?\r\n"));
    mock_uart_push_rx_str("Connected\r\nOK\r\n");
    bluetooth_task();
    assert(bluetooth_is_connected());

    /* Per-task cap (128 bytes): >128 bytes drained across two bluetooth_task() calls */
    for (int i = 0; i < 12; i++) {
        mock_uart_push_rx_str("+LEDPAGE:01\r\n"); /* 12 * 13 = 156 bytes > 128 */
    }
    mock_uart_push_rx_str("+LEDPAGE:0A\r\n");
    bluetooth_task(); /* drains first 128 bytes */
    assert(bluetooth_keyboard_leds() == 0x01U);
    bluetooth_task(); /* drains remaining bytes including +LEDPAGE:0A */
    assert(bluetooth_keyboard_leds() == 0x0AU);
}

/* 20. Regression (C3): interrupting a 10 ms PC2 wake pulse MUST NEVER leave PC2 stuck LOW */
static void test_wake_pulse_interruption_never_sticks_pc2_low(void) {
    /* Sub-case A: switch channel 5 ms into PC2 wake pulse -> completes wake & targets new channel */
    init_to_done("Connected\r\n");
    bt_uart_enter_deepsleep();
    mock_advance_ms(800);
    bluetooth_task();
    assert(bt_uart_get_state() == BT_STATE_SLEEP);

    mock_uart_clear_tx();
    bt_uart_select_and_connect(1);
    assert(g_mock.pin_level[C2] == 0U);
    mock_advance_ms(5);
    bluetooth_task();
    bt_uart_select_and_connect(2); /* interrupt mid-pulse */
    assert(g_mock.pin_level[C2] == 0U);
    assert(bt_uart_get_channel() == 2U);

    mock_advance_ms(5); /* total 10 ms -> PC2 MUST go HIGH */
    bluetooth_task();
    assert(g_mock.pin_level[C2] == 1U);
    mock_advance_ms(250);
    bluetooth_task();
    assert(tx_equals_str("AT+KEYBOARD=2\r\n"));
    mock_uart_clear_tx();
    mock_advance_ms(40);
    bluetooth_task();
    assert(tx_equals_str("AT+CONN=3\r\n"));

    /* Sub-case B: disconnect 5 ms into PC2 wake pulse -> releases PC2 HIGH immediately */
    bt_uart_enter_deepsleep();
    mock_advance_ms(800);
    bluetooth_task();
    bt_uart_select_and_connect(1);
    assert(g_mock.pin_level[C2] == 0U);
    mock_advance_ms(5);
    bt_uart_disconnect();
    assert(g_mock.pin_level[C2] == 1U);

    /* Sub-case C: enter_deepsleep 5 ms into PC2 wake pulse -> releases PC2 HIGH immediately */
    bt_uart_enter_deepsleep();
    mock_advance_ms(800);
    bluetooth_task();
    bt_uart_start_pairing(3);
    assert(g_mock.pin_level[C2] == 0U);
    mock_advance_ms(5);
    bt_uart_enter_deepsleep();
    assert(g_mock.pin_level[C2] == 1U);
}

/* 21. Regression (H5): late "System is up" cancels deferred cmd & disconnect/sleep during init */
static void test_reinit_cancels_deferred_and_pending_disconnect_sleep(void) {
    /* Sub-case A: late "System is up" cancels pending AT+DISCOVER=2 so init is never interleaved */
    init_to_done("Disconnect\r\n");
    bt_uart_start_pairing(1);
    mock_uart_clear_tx();

    mock_advance_ms(10);
    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    assert(tx_equals_str("AT\r\n"));

    mock_uart_clear_tx();
    mock_advance_ms(30); /* 40 ms since start_pairing -> MUST NOT fire AT+DISCOVER=2! */
    bluetooth_task();
    assert(g_mock.uart_tx_len == 0U);

    /* Sub-case B: bt_uart_disconnect() during BT_INIT_* cancels boot reconnect & does not TX mid-init */
    mock_reset();
    bluetooth_init();
    bt_uart_request_boot_reconnect();
    mock_uart_clear_tx();
    bt_uart_disconnect();
    assert(g_mock.uart_tx_len == 0U);

    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    for (size_t i = 0; i < 6; i++) {
        mock_uart_clear_tx();
        mock_uart_push_rx_str("OK\r\n");
        mock_advance_ms(40);
        bluetooth_task();
        bluetooth_task();
    }
    mock_uart_clear_tx();
    mock_uart_push_rx_str("Connected\r\nOK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    /* Pending disconnect runs right after BT_INIT_DONE instead of boot reconnect */
    assert(tx_equals_str("AT+DISCONN\r\n"));
    assert(bt_uart_get_state() == BT_STATE_DISCONNECTED);

    /* Sub-case C: bt_uart_enter_deepsleep() during BT_INIT_* executes cleanly after BT_INIT_DONE */
    mock_reset();
    bluetooth_init();
    bt_uart_request_boot_reconnect();
    mock_uart_clear_tx();
    bt_uart_enter_deepsleep();
    assert(g_mock.uart_tx_len == 0U);
    assert(bt_uart_is_sleep_pending());

    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    for (size_t i = 0; i < 6; i++) {
        mock_uart_clear_tx();
        mock_uart_push_rx_str("OK\r\n");
        mock_advance_ms(40);
        bluetooth_task();
        bluetooth_task();
    }
    mock_uart_clear_tx();
    mock_uart_push_rx_str("Disconnect\r\nOK\r\n");
    mock_advance_ms(40);
    bluetooth_task();
    assert(tx_equals_str("AT+DISCONN\r\n"));
    mock_uart_clear_tx();
    mock_advance_ms(800);
    bluetooth_task();
    assert(tx_equals_str("AT+DEEPSLEEP\r\n"));
    assert(bt_uart_get_state() == BT_STATE_SLEEP);
}

/* 22. Regression (M3): self-healing AT+CONN? probe checks keys[1..5] when keys[0]==0 */
static void test_self_healing_probe_all_key_slots(void) {
    init_to_done("Disconnect\r\n");
    bt_uart_start_pairing(1);
    mock_advance_ms(40);
    bluetooth_task(); /* sends AT+DISCOVER=2 */
    mock_uart_clear_tx();

    mock_advance_ms(1600);
    report_keyboard_t rep = {.mods = 0x00, .reserved = 0x00, .keys = {0x00, 0x04, 0, 0, 0, 0}};
    bluetooth_send_keyboard(&rep);
    assert(tx_equals_str("AT+CONN?\r\n"));
}

int main(void) {
    test_init_gpio_uart_and_wake_pulse();
    test_init_early_system_is_up();
    test_init_boot_wait_timeout_1500ms();
    test_init_at_retries_and_full_sequence();
    test_late_system_is_up_retriggers_init();
    test_pending_connect_during_init();
    test_pending_pairing_during_init();
    test_boot_reconnect_disconnected_vs_connected();
    test_hid_gating_all_states();
    test_hid_binary_frames_and_mouse_clamping();
    test_nkro_and_keyboard_leds();
    test_raw_hid_usb_forwarding();
    test_enter_deepsleep_sequence();
    test_nonblocking_wake_from_sleep_connect();
    test_nonblocking_wake_from_sleep_pairing();
    test_awake_connect_and_pairing();
    test_disconnect_cancels_deferred();
    test_invalid_channel_rejection();
    test_rx_drain_edge_cases();
    test_wake_pulse_interruption_never_sticks_pc2_low();
    test_reinit_cancels_deferred_and_pending_disconnect_sleep();
    test_self_healing_probe_all_key_slots();
    printf("test_bt_uart: ALL 22 TESTS PASSED\n");
    return 0;
}
