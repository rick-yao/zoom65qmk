// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "bt_uart.h"

#include <ch.h>
#include <hal.h>
#include <string.h>

#include "blackbox.h"
#include "bluetooth.h"
#include "gpio.h"
#include "host.h"
#include "timer.h"
#include "usb_util.h"
#include "wait.h"

#ifndef ZOOM65_BT_SERIAL_DRIVER
#    define ZOOM65_BT_SERIAL_DRIVER SD2
#endif
#ifndef ZOOM65_BT_TX_PIN
#    define ZOOM65_BT_TX_PIN A2
#endif
#ifndef ZOOM65_BT_RX_PIN
#    define ZOOM65_BT_RX_PIN A3
#endif
#ifndef ZOOM65_BT_WAKE_PIN
#    define ZOOM65_BT_WAKE_PIN C2
#endif
#ifndef ZOOM65_BT_BAUD
#    define ZOOM65_BT_BAUD 115200
#endif
#ifndef ZOOM65_BT_DEVICE_NAME
#    define ZOOM65_BT_DEVICE_NAME "Zoom65 V2 OpenQMK"
#endif

#define BT_RX_BUF_SIZE         128U
#define BT_RX_MAX_PER_TASK     128U
#define BT_TX_TIMEOUT_MS       20U
#define BT_INIT_BOOT_WAIT_MS   1500U
#define BT_INIT_STEP_MIN_MS    40U
#define BT_INIT_STEP_MAX_MS    150U
#define BT_INIT_AT_MAX_RETRIES 3U
#define BT_WAKE_PULSE_LOW_MS   10U
#define BT_WAKE_SETTLE_MS      250U
#define BT_CMD_FOLLOWUP_MS     40U
#define BT_DEEPSLEEP_DELAY_MS  800U

typedef enum {
    BT_INIT_WAIT_BOOT = 0,
    BT_INIT_AT,
    BT_INIT_NAME,
    BT_INIT_VIDPID,
    BT_INIT_AUTOIDLE,
    BT_INIT_AUTOEVENT,
    BT_INIT_EVENT_MASK,
    BT_INIT_QUERY_CONN,
    BT_INIT_DONE,
} bt_init_step_t;

typedef enum {
    BT_DEFERRED_NONE = 0,
    BT_DEFERRED_WAKE_RELEASE_CONN,
    BT_DEFERRED_WAKE_RELEASE_DISCOVER,
    BT_DEFERRED_SELECT_CONN,
    BT_DEFERRED_SELECT_DISCOVER,
    BT_DEFERRED_CONN,
    BT_DEFERRED_DISCOVER,
    BT_DEFERRED_DEEPSLEEP,
} bt_deferred_cmd_t;

typedef enum {
    BT_PENDING_NONE = 0,
    BT_PENDING_CONNECT,
    BT_PENDING_PAIR,
    BT_PENDING_DISCONNECT,
    BT_PENDING_DEEPSLEEP,
} bt_pending_action_t;

static bt_parser_state_t bt_parser;
static bool              bt_uart_started = false;
static uint8_t           bt_channel      = 1;

static char   bt_rx_buf[BT_RX_BUF_SIZE];
static size_t bt_rx_len      = 0;
static bool   bt_rx_overflow = false;

static bt_init_step_t      bt_init_step        = BT_INIT_DONE;
static uint32_t            bt_init_timer       = 0;
static bool                bt_init_cmd_sent    = false;
static uint8_t             bt_init_at_retries  = 0;
static bt_deferred_cmd_t   bt_deferred_cmd     = BT_DEFERRED_NONE;
static uint32_t            bt_deferred_timer   = 0;
static uint32_t            bt_deferred_delay   = 0;
static bool                bt_wake_pin_low     = false;
static bt_pending_action_t bt_pending_action   = BT_PENDING_NONE;
static uint8_t             bt_pending_channel  = 1;
static bool                bt_boot_reconnect   = false;
static uint32_t            bt_hid_log_timer    = 0;
static uint32_t            bt_pair_probe_timer = 0;

static const SerialConfig bt_serial_cfg = {
    .speed = ZOOM65_BT_BAUD,
    .ctrl1 = 0,
    .ctrl2 = USART_CTRL2_STOPBN1_BITS,
    .ctrl3 = 0,
};

static void bt_uart_write(const uint8_t *data, size_t len) {
    if (!bt_uart_started || data == NULL || len == 0) {
        return;
    }
    (void)sdWriteTimeout(&ZOOM65_BT_SERIAL_DRIVER, data, len, TIME_MS2I(BT_TX_TIMEOUT_MS));
}

static void bt_uart_write_str(const char *str) {
    if (str == NULL) {
        return;
    }
    bt_uart_write((const uint8_t *)str, strlen(str));
}

static void bt_uart_pulse_wake(void) {
    /* Stock firmware @0x08012604: PC2 LOW 10 ms -> HIGH -> wait 10 ms */
    gpio_write_pin_low(ZOOM65_BT_WAKE_PIN);
    wait_ms(10);
    gpio_write_pin_high(ZOOM65_BT_WAKE_PIN);
    wait_ms(10);
}

static int8_t clamp_to_i8(int16_t v) {
    if (v > 127) {
        return 127;
    }
    if (v < -128) {
        return -128;
    }
    return (int8_t)v;
}

static void bt_uart_send_select_channel(uint8_t channel) {
    char   cmd[20];
    size_t n = bt_encode_select_channel(cmd, sizeof(cmd), channel);
    if (n > 0) {
        bt_uart_write((const uint8_t *)cmd, n);
    }
}

static void bt_uart_release_wake_pin_if_low(void) {
    if (bt_wake_pin_low) {
        gpio_write_pin_high(ZOOM65_BT_WAKE_PIN);
        bt_wake_pin_low = false;
    }
}

static void bt_uart_restart_init(void) {
    /* Cancel any stale deferred command & release PC2 so deferred commands never
     * interleave into the AT init sequence or leave PC2 stuck LOW. */
    bt_deferred_cmd    = BT_DEFERRED_NONE;
    bt_uart_release_wake_pin_if_low();
    bt_init_step       = BT_INIT_AT;
    bt_init_timer      = timer_read32();
    bt_init_cmd_sent   = false;
    bt_init_at_retries = 0;
    bt_parser.last_ok  = false;
}

static uint8_t bt_report_first_active_key(const report_keyboard_t *report) {
    for (size_t i = 0; i < 6U; i++) {
        if (report->keys[i] != 0U) {
            return report->keys[i];
        }
    }
    return 0U;
}

static void bt_uart_drain_rx(void) {
    if (!bt_uart_started) {
        return;
    }

    for (size_t i = 0; i < BT_RX_MAX_PER_TASK; i++) {
        msg_t c = sdGetTimeout(&ZOOM65_BT_SERIAL_DRIVER, TIME_IMMEDIATE);
        if (c < 0) {
            break;
        }

        char ch = (char)(c & 0xFF);
        if (ch == '\r' || ch == '\n') {
            if (!bt_rx_overflow && bt_rx_len > 0) {
                bt_rx_buf[bt_rx_len] = '\0';
                bool            prev_ready = bt_parser.system_ready;
                bt_conn_state_t prev_state = bt_parser.state;
                bool            prev_err   = bt_parser.last_error;
                bt_parser.system_ready     = false;
                bt_parser.last_event       = 0;
                bool matched = bt_parser_feed_line(&bt_parser, bt_rx_buf);
                if (bt_parser.last_event != 0U) {
                    blackbox_log(BB_EVT_BT_EVENT_HEX, (uint8_t)bt_parser.state, bt_parser.last_event);
                } else if (bt_parser.last_error && !prev_err && bt_init_step == BT_INIT_DONE) {
                    blackbox_log(BB_EVT_BT_EVENT_HEX, (uint8_t)bt_parser.state, 0xEEEEU);
                } else if (bt_parser.state != prev_state) {
                    blackbox_log(BB_EVT_BT_STATE, (uint8_t)bt_parser.state, bt_channel);
                } else if (!matched && bt_init_step == BT_INIT_DONE && bt_parser.state == BT_STATE_PAIRING) {
                    /* Diagnostic breadcrumb: capture first 2 ASCII bytes under dedicated event ID */
                    uint16_t tag = (uint16_t)(((uint16_t)(uint8_t)bt_rx_buf[0] << 8) |
                                              (uint8_t)(bt_rx_len > 1U ? bt_rx_buf[1] : 0U));
                    blackbox_log(BB_EVT_BT_RX_UNKNOWN, (uint8_t)bt_parser.state, tag);
                }
                if (bt_parser.system_ready) {
                    /* Fresh "System is up" banner: if init had already timed out or finished,
                     * re-run AT setup so AT+AUTOEVENT=ENABLE / AT+EVENT=00FF are never lost. */
                    if (bt_init_step == BT_INIT_DONE) {
                        blackbox_log(BB_EVT_BT_CMD, 6U, bt_channel); /* 6 = reinit */
                        if (prev_state == BT_STATE_CONNECTED && bt_pending_action == BT_PENDING_NONE) {
                            bt_boot_reconnect = true;
                        }
                        bt_uart_restart_init();
                    }
                } else {
                    bt_parser.system_ready = prev_ready;
                }
            }
            bt_rx_len      = 0;
            bt_rx_overflow = false;
        } else if (!bt_rx_overflow) {
            if (bt_rx_len < (BT_RX_BUF_SIZE - 1U)) {
                bt_rx_buf[bt_rx_len++] = ch;
            } else {
                bt_rx_overflow = true;
            }
        }
    }
}

static void bt_uart_service_init(void) {
    if (bt_init_step == BT_INIT_DONE) {
        return;
    }

    if (bt_init_step == BT_INIT_WAIT_BOOT) {
        if (!bt_parser.system_ready && timer_elapsed32(bt_init_timer) < BT_INIT_BOOT_WAIT_MS) {
            return;
        }
        bt_uart_restart_init();
    }

    if (!bt_init_cmd_sent) {
        bt_parser.last_ok    = false;
        bt_parser.last_error = false;
        switch (bt_init_step) {
            case BT_INIT_AT:
                bt_uart_write_str("AT\r\n");
                break;
            case BT_INIT_NAME:
                bt_uart_write_str("AT+NAME=" ZOOM65_BT_DEVICE_NAME "\r\n");
                break;
            case BT_INIT_VIDPID:
                bt_uart_write_str("AT+VIDPID=1EA8CCBB\r\n");
                break;
            case BT_INIT_AUTOIDLE:
                bt_uart_write_str("AT+AUTOIDLE=DISABLE\r\n");
                break;
            case BT_INIT_AUTOEVENT:
                bt_uart_write_str("AT+AUTOEVENT=ENABLE\r\n");
                break;
            case BT_INIT_EVENT_MASK:
                bt_uart_write_str("AT+EVENT=00FF\r\n");
                break;
            case BT_INIT_QUERY_CONN:
                bt_uart_write_str("AT+CONN?\r\n");
                break;
            case BT_INIT_WAIT_BOOT:
            case BT_INIT_DONE:
            default:
                bt_init_step = BT_INIT_DONE;
                return;
        }
        bt_init_cmd_sent = true;
        bt_init_timer    = timer_read32();
        return;
    }

    uint32_t elapsed = timer_elapsed32(bt_init_timer);
    bool     acked   = (bt_parser.last_ok || bt_parser.last_error) && (elapsed >= BT_INIT_STEP_MIN_MS);
    bool     timedout = (elapsed >= BT_INIT_STEP_MAX_MS);
    if (!acked && !timedout) {
        return;
    }

    if (bt_init_step == BT_INIT_AT && !bt_parser.last_ok && bt_init_at_retries < BT_INIT_AT_MAX_RETRIES) {
        bt_init_at_retries++;
        bt_init_cmd_sent = false;
        return;
    }

    bt_init_cmd_sent = false;
    switch (bt_init_step) {
        case BT_INIT_AT:
            bt_init_step = BT_INIT_NAME;
            break;
        case BT_INIT_NAME:
            bt_init_step = BT_INIT_VIDPID;
            break;
        case BT_INIT_VIDPID:
            bt_init_step = BT_INIT_AUTOIDLE;
            break;
        case BT_INIT_AUTOIDLE:
            bt_init_step = BT_INIT_AUTOEVENT;
            break;
        case BT_INIT_AUTOEVENT:
            bt_init_step = BT_INIT_EVENT_MASK;
            break;
        case BT_INIT_EVENT_MASK:
            bt_init_step = BT_INIT_QUERY_CONN;
            break;
        case BT_INIT_QUERY_CONN:
            bt_init_step = BT_INIT_DONE;
            blackbox_log(BB_EVT_BT_INIT_STEP, (uint8_t)BT_INIT_DONE, (uint16_t)bt_parser.state);
            if (bt_pending_action == BT_PENDING_PAIR) {
                bt_pending_action = BT_PENDING_NONE;
                bt_uart_start_pairing(bt_pending_channel);
            } else if (bt_pending_action == BT_PENDING_CONNECT) {
                bt_pending_action = BT_PENDING_NONE;
                bt_uart_select_and_connect(bt_pending_channel);
            } else if (bt_pending_action == BT_PENDING_DISCONNECT) {
                bt_pending_action = BT_PENDING_NONE;
                bt_uart_disconnect();
            } else if (bt_pending_action == BT_PENDING_DEEPSLEEP) {
                bt_pending_action = BT_PENDING_NONE;
                bt_uart_enter_deepsleep();
            } else if (bt_boot_reconnect && bt_parser.state != BT_STATE_CONNECTED) {
                bt_boot_reconnect = false;
                bt_uart_select_and_connect(bt_channel);
            }
            break;
        case BT_INIT_WAIT_BOOT:
        case BT_INIT_DONE:
        default:
            bt_init_step = BT_INIT_DONE;
            break;
    }
}

static void bt_uart_service_deferred(void) {
    if (bt_deferred_cmd == BT_DEFERRED_NONE) {
        return;
    }
    if (timer_elapsed32(bt_deferred_timer) < bt_deferred_delay) {
        return;
    }

    bt_deferred_cmd_t cmd = bt_deferred_cmd;
    bt_deferred_cmd       = BT_DEFERRED_NONE;

    switch (cmd) {
        case BT_DEFERRED_WAKE_RELEASE_CONN:
            /* Non-blocking PC2 wake release (eliminates 20 ms main-loop stall!) */
            gpio_write_pin_high(ZOOM65_BT_WAKE_PIN);
            bt_wake_pin_low   = false;
            bt_deferred_cmd   = BT_DEFERRED_SELECT_CONN;
            bt_deferred_timer = timer_read32();
            bt_deferred_delay = BT_WAKE_SETTLE_MS;
            break;
        case BT_DEFERRED_WAKE_RELEASE_DISCOVER:
            gpio_write_pin_high(ZOOM65_BT_WAKE_PIN);
            bt_wake_pin_low   = false;
            bt_deferred_cmd   = BT_DEFERRED_SELECT_DISCOVER;
            bt_deferred_timer = timer_read32();
            bt_deferred_delay = BT_WAKE_SETTLE_MS;
            break;
        case BT_DEFERRED_SELECT_CONN:
            bt_uart_send_select_channel(bt_channel);
            bt_deferred_cmd   = BT_DEFERRED_CONN;
            bt_deferred_timer = timer_read32();
            bt_deferred_delay = BT_CMD_FOLLOWUP_MS;
            break;
        case BT_DEFERRED_SELECT_DISCOVER:
            bt_uart_send_select_channel(bt_channel);
            bt_deferred_cmd   = BT_DEFERRED_DISCOVER;
            bt_deferred_timer = timer_read32();
            bt_deferred_delay = BT_CMD_FOLLOWUP_MS;
            break;
        case BT_DEFERRED_CONN:
            bt_uart_write_str("AT+CONN=3\r\n");
            break;
        case BT_DEFERRED_DISCOVER:
            bt_uart_write_str("AT+DISCOVER=2\r\n");
            break;
        case BT_DEFERRED_DEEPSLEEP:
            bt_uart_write_str("AT+DEEPSLEEP\r\n");
            bt_parser.state = BT_STATE_SLEEP;
            break;
        case BT_DEFERRED_NONE:
        default:
            break;
    }
}

/* ============================================================================
 * QMK custom Bluetooth driver interface (drivers/bluetooth/bluetooth.h)
 * ============================================================================ */

void bluetooth_init(void) {
    bt_parser_init(&bt_parser);
    bt_rx_len         = 0;
    bt_rx_overflow    = false;
    bt_channel        = 1;
    bt_deferred_cmd   = BT_DEFERRED_NONE;
    bt_wake_pin_low   = false;
    bt_boot_reconnect = false;
    bt_hid_log_timer  = 0;

    /* Configure PC2 wake/reset pin and USART2 pins under system lock so
     * GPIOA->CFGLR/CFGHR cannot race with the 15.625 kHz MY9373 scan ISR. */
    osalSysLock();
    gpio_set_pin_output_push_pull(ZOOM65_BT_WAKE_PIN);
    gpio_write_pin_high(ZOOM65_BT_WAKE_PIN);
    palSetLineMode(ZOOM65_BT_TX_PIN, PAL_MODE_AT32_MUX_PUSHPULL);
    palSetLineMode(ZOOM65_BT_RX_PIN, PAL_MODE_INPUT_PULLUP);
    osalSysUnlock();

    sdStart(&ZOOM65_BT_SERIAL_DRIVER, &bt_serial_cfg);
    bt_uart_started = true;

    /* Hardware wake/reset pulse on PC2 */
    bt_uart_pulse_wake();

    /* Run AT initialization non-blockingly from bluetooth_task() */
    bt_init_step       = BT_INIT_WAIT_BOOT;
    bt_init_timer      = timer_read32();
    bt_init_cmd_sent   = false;
    bt_init_at_retries = 0;
    bt_pending_action  = BT_PENDING_NONE;
}

void bluetooth_task(void) {
    bt_uart_drain_rx();
    bt_uart_service_init();
    bt_uart_service_deferred();
}

bool bluetooth_is_connected(void) {
    return bt_parser.state == BT_STATE_CONNECTED;
}

bool bluetooth_can_send_nkro(void) {
    /* Stock BT module AT+HID= protocol only supports 6KRO keyboard reports */
    return false;
}

uint8_t bluetooth_keyboard_leds(void) {
    return bt_parser.led_state;
}

void bluetooth_send_keyboard(report_keyboard_t *report) {
    if (report == NULL || bt_init_step != BT_INIT_DONE) {
        return;
    }
    uint8_t first_key  = bt_report_first_active_key(report);
    bool    has_active = (report->mods != 0U || first_key != 0U);
    if (bt_parser.state != BT_STATE_CONNECTED) {
        /* Self-healing probe: if the BT module paired silently without pushing +EVENT:0004,
         * query AT+CONN? on the user's first keypress (>= 1.5 s after pairing started). */
        if (bt_parser.state == BT_STATE_PAIRING && bt_deferred_cmd == BT_DEFERRED_NONE &&
            has_active && timer_elapsed32(bt_pair_probe_timer) >= 1500U) {
            bt_pair_probe_timer = timer_read32();
            bt_uart_write_str("AT+CONN?\r\n");
        }
        return;
    }
    uint8_t frame[18];
    size_t  n = bt_encode_hid_keyboard(frame, sizeof(frame), report->mods, report->keys);
    if (n > 0) {
        bt_uart_write(frame, n);
        if (has_active &&
            (bt_hid_log_timer == 0U || timer_elapsed32(bt_hid_log_timer) >= 1000U)) {
            bt_hid_log_timer = timer_read32();
            blackbox_log(BB_EVT_BT_CMD, 7U, (uint16_t)(((uint16_t)report->mods << 8) | first_key));
        }
    }
}

void bluetooth_send_nkro(report_nkro_t *report) {
    (void)report;
}

void bluetooth_send_mouse(report_mouse_t *report) {
    if (report == NULL || bt_init_step != BT_INIT_DONE || bt_parser.state != BT_STATE_CONNECTED) {
        return;
    }
    uint8_t frame[18];
    size_t  n = bt_encode_hid_mouse(frame, sizeof(frame), report->buttons, clamp_to_i8(report->x), clamp_to_i8(report->y), clamp_to_i8(report->v), clamp_to_i8(report->h));
    if (n > 0) {
        bt_uart_write(frame, n);
    }
}

void bluetooth_send_consumer(uint16_t usage) {
    if (bt_init_step != BT_INIT_DONE || bt_parser.state != BT_STATE_CONNECTED) {
        return;
    }
    uint8_t frame[17];
    size_t  n = bt_encode_hid_consumer(frame, sizeof(frame), usage);
    if (n > 0) {
        bt_uart_write(frame, n);
    }
}

void bluetooth_send_system(uint16_t usage) {
    /* System control HID report ID is not used by stock BT module */
    (void)usage;
}

void bluetooth_send_raw_hid(uint8_t *data, uint8_t length) {
#ifdef RAW_ENABLE
    /* Keep Vial / VIA Raw HID responsive over USB even when active typing output is Bluetooth */
    host_driver_t *usb_drv = host_get_driver();
    if (usb_connected_state() && usb_drv != NULL && usb_drv->send_raw_hid != NULL) {
        usb_drv->send_raw_hid(data, length);
    }
#else
    (void)data;
    (void)length;
#endif
}

/* ============================================================================
 * Zoom65 V2 Wireless BT control APIs
 * ============================================================================ */

static bool bt_uart_prepare_channel(uint8_t channel) {
    bt_channel = channel;

    if (bt_wake_pin_low) {
        /* Already in the middle of a 10 ms LOW wake pulse on PC2: keep PC2 LOW and
         * let bt_uart_service_deferred() finish releasing it, targeting the new channel. */
        return true;
    }

    if (bt_parser.state == BT_STATE_SLEEP) {
        /* Start non-blocking 10 ms LOW pulse on PC2 (released in bt_uart_service_deferred) */
        gpio_write_pin_low(ZOOM65_BT_WAKE_PIN);
        bt_wake_pin_low = true;
        bt_parser.state = BT_STATE_IDLE;
        blackbox_log(BB_EVT_BT_CMD, 5U, channel); /* 5 = wake */
        return true;
    }

    bt_uart_send_select_channel(channel);
    return false;
}

void bt_uart_select_and_connect(uint8_t channel) {
    if (channel < 1U || channel > 3U) {
        return;
    }
    if (bt_init_step == BT_INIT_DONE && bt_parser.state == BT_STATE_CONNECTED &&
        bt_channel == channel && bt_deferred_cmd == BT_DEFERRED_NONE && !bt_wake_pin_low) {
        return;
    }
    blackbox_log(BB_EVT_BT_CMD, 1U, channel); /* 1 = connect */
    if (bt_init_step != BT_INIT_DONE) {
        bt_pending_action  = BT_PENDING_CONNECT;
        bt_pending_channel = channel;
        return;
    }
    bool was_waking      = bt_wake_pin_low;
    bool woke_from_sleep = bt_uart_prepare_channel(channel);
    bt_deferred_cmd      = woke_from_sleep ? BT_DEFERRED_WAKE_RELEASE_CONN : BT_DEFERRED_CONN;
    if (!was_waking) {
        bt_deferred_timer = timer_read32();
        bt_deferred_delay = woke_from_sleep ? BT_WAKE_PULSE_LOW_MS : BT_CMD_FOLLOWUP_MS;
    }
}

void bt_uart_start_pairing(uint8_t channel) {
    if (channel < 1U || channel > 3U) {
        return;
    }
    blackbox_log(BB_EVT_BT_CMD, 2U, channel); /* 2 = pair */
    if (bt_init_step != BT_INIT_DONE) {
        bt_pending_action  = BT_PENDING_PAIR;
        bt_pending_channel = channel;
        return;
    }
    bool was_waking      = bt_wake_pin_low;
    bool woke_from_sleep = bt_uart_prepare_channel(channel);
    bt_parser.state      = BT_STATE_PAIRING;
    bt_pair_probe_timer  = timer_read32();
    bt_deferred_cmd      = woke_from_sleep ? BT_DEFERRED_WAKE_RELEASE_DISCOVER : BT_DEFERRED_DISCOVER;
    if (!was_waking) {
        bt_deferred_timer = timer_read32();
        bt_deferred_delay = woke_from_sleep ? BT_WAKE_PULSE_LOW_MS : BT_CMD_FOLLOWUP_MS;
    }
}

void bt_uart_request_boot_reconnect(void) {
    bt_boot_reconnect = true;
    if (bt_init_step == BT_INIT_DONE && bt_parser.state != BT_STATE_CONNECTED) {
        bt_boot_reconnect = false;
        bt_uart_select_and_connect(bt_channel);
    }
}

void bt_uart_disconnect(void) {
    blackbox_log(BB_EVT_BT_CMD, 3U, bt_channel); /* 3 = disconnect */
    bt_boot_reconnect = false;
    bt_deferred_cmd   = BT_DEFERRED_NONE;
    bt_uart_release_wake_pin_if_low();
    if (bt_init_step != BT_INIT_DONE) {
        bt_pending_action = BT_PENDING_DISCONNECT;
        return;
    }
    bt_uart_write_str("AT+DISCONN\r\n");
    bt_parser.state = BT_STATE_DISCONNECTED;
}

void bt_uart_enter_deepsleep(void) {
    blackbox_log(BB_EVT_BT_CMD, 4U, bt_channel); /* 4 = deepsleep */
    bt_boot_reconnect = false;
    bt_uart_release_wake_pin_if_low();
    if (bt_init_step != BT_INIT_DONE) {
        bt_pending_action = BT_PENDING_DEEPSLEEP;
        return;
    }
    /* Stock firmware @0x08012860: send AT+DISCONN, wait 800 ms, then AT+DEEPSLEEP */
    bt_uart_write_str("AT+DISCONN\r\n");
    bt_parser.state   = BT_STATE_DISCONNECTED;
    bt_deferred_cmd   = BT_DEFERRED_DEEPSLEEP;
    bt_deferred_timer = timer_read32();
    bt_deferred_delay = BT_DEEPSLEEP_DELAY_MS;
}

void bt_uart_cancel_deepsleep(void) {
    if (bt_deferred_cmd == BT_DEFERRED_DEEPSLEEP) {
        bt_deferred_cmd = BT_DEFERRED_NONE;
    }
    if (bt_pending_action == BT_PENDING_DEEPSLEEP) {
        bt_pending_action = BT_PENDING_NONE;
    }
}

bool bt_uart_is_sleep_pending(void) {
    return (bt_parser.state == BT_STATE_SLEEP) ||
           (bt_deferred_cmd == BT_DEFERRED_DEEPSLEEP) ||
           (bt_pending_action == BT_PENDING_DEEPSLEEP);
}

bt_conn_state_t bt_uart_get_state(void) {
    return bt_parser.state;
}

uint8_t bt_uart_get_channel(void) {
    return bt_channel;
}
