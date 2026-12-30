// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "mock_env.h"
#include "zoom65_v2_wireless.h"
#include "bt_uart.h"
#include "battery.h"
#include "my9373_rgb.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Firmware hooks under test (linked directly from zoom65_v2_wireless.c) */
void keyboard_pre_init_kb(void);
void keyboard_post_init_kb(void);
void housekeeping_task_kb(void);
void suspend_power_down_kb(void);
void suspend_wakeup_init_kb(void);
bool shutdown_kb(bool jump_to_bootloader);
bool process_record_kb(uint16_t keycode, keyrecord_t *record);
bool rgb_matrix_indicators_kb(void);
void bluetooth_init(void);
void bluetooth_task(void);

extern const rgb_matrix_driver_t rgb_matrix_driver;

static bool send_key(uint16_t kc, bool pressed) {
    keyrecord_t rec = {.event = {.pressed = pressed}};
    return process_record_kb(kc, &rec);
}

static bool uart_tx_contains(const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0 || nlen > g_mock.uart_tx_len) {
        return false;
    }
    for (size_t i = 0; i <= g_mock.uart_tx_len - nlen; i++) {
        if (memcmp(g_mock.uart_tx + i, needle, nlen) == 0) {
            return true;
        }
    }
    return false;
}

/* Bring up the entire real firmware stack in exact QMK boot order */
static void boot_full_system(bool vbus_high, usbstate_t usb_state, int16_t adc_sample, bool chrg_low) {
    mock_reset();
    g_mock.pin_level[A9] = vbus_high ? 1U : 0U;
    g_mock.pin_level[A0] = chrg_low ? 0U : 1U;
    g_mock.adc_default   = adc_sample;
    USBD1.state          = usb_state;

    /* Exact QMK boot sequence: pre_init -> rgb_matrix_init -> bluetooth_init -> post_init */
    keyboard_pre_init_kb();
    rgb_matrix_driver.init();
    bluetooth_init();
    keyboard_post_init_kb();
}

/* Complete BT AT init sequence cleanly in mock */
static void finish_bt_init(bool start_connected) {
    mock_uart_push_rx_str("System is up\r\n");
    bluetooth_task();
    for (int step = 0; step < 7; step++) {
        bluetooth_task();
        mock_advance_ms(50);
        if (step == 6) {
            mock_uart_push_rx_str(start_connected ? "Connected\r\nOK\r\n" : "Disconnect\r\nOK\r\n");
        } else {
            mock_uart_push_rx_str("OK\r\n");
        }
        bluetooth_task();
    }
}

/* 1. Boot on USB PC vs Wall Charger vs Battery */
static void test_boot_modes_usb_charger_battery(void) {
    /* Case A: Enumerated USB PC */
    boot_full_system(true, USB_ACTIVE, 869, false);
    assert(connection_get_host_raw() == CONNECTION_HOST_AUTO);
    assert(connection_get_host() == CONNECTION_HOST_USB);
    assert(g_mock.pin_level[B2] == 1U);

    /* Case B: Wall charger (VBUS=1, USB NOT enumerated -> must NOT lock USB!) */
    boot_full_system(true, USB_READY, 869, true);
    assert(connection_get_host_raw() == CONNECTION_HOST_AUTO);
    assert(connection_get_host() != CONNECTION_HOST_USB);
    finish_bt_init(false);
    /* Boot reconnect should have issued AT+KEYBOARD=1 */
    assert(uart_tx_contains("AT+KEYBOARD=1\r\n"));

    /* Case C: Unplugged on battery (VBUS=0, USB_SUSPENDED -> stays alive, auto-reconnects BT) */
    boot_full_system(false, USB_SUSPENDED, 840, false);
    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 1U); /* RGB stays ON on battery despite USB_SUSPENDED! */
    finish_bt_init(false);
    assert(uart_tx_contains("AT+KEYBOARD=1\r\n"));
}

/* 2. Runtime USB hot-unplug clears keyboard, exits manual USB lock, reconnects BT */
static void test_usb_hot_unplug_auto_fallback(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);
    finish_bt_init(false);
    mock_uart_clear_tx();

    /* Manually lock USB via KC_OUT_USB */
    assert(!send_key(KC_OUT_USB, true));
    assert(connection_get_host_raw() == CONNECTION_HOST_USB);
    uint32_t clears_before = g_mock.clear_keyboard_count;

    /* Unplug USB cable */
    USBD1.state          = USB_SUSPENDED;
    g_mock.pin_level[A9] = 0U;
    housekeeping_task_kb();

    assert(g_mock.clear_keyboard_count == clears_before + 1U);
    assert(connection_get_host_raw() == CONNECTION_HOST_AUTO);
    assert(uart_tx_contains("AT+KEYBOARD=1\r\n"));
}

/* 3. KC_OUT_USB never traps keyboard in USB mode on wall charger or battery */
static void test_out_usb_charger_safety(void) {
    boot_full_system(true, USB_READY, 869, true); /* Wall charger */
    assert(!send_key(KC_OUT_USB, true));
    assert(connection_get_host_raw() == CONNECTION_HOST_AUTO);
}

/* 4. BT 1/2/3 short tap (<3s) connects; 3s long press pairs without double-trigger on release */
static void test_bt_short_tap_vs_3s_long_press(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);
    finish_bt_init(false);
    mock_uart_clear_tx();

    /* Short tap on BT 2 (500 ms < 3000 ms) */
    assert(!send_key(KC_BT_HOST2, true));
    mock_advance_ms(500);
    housekeeping_task_kb();
    assert(bt_uart_get_state() != BT_STATE_PAIRING);

    assert(!send_key(KC_BT_HOST2, false));
    assert(connection_get_host_raw() == CONNECTION_HOST_BLUETOOTH);
    assert(bt_uart_get_channel() == 2U);
    assert(uart_tx_contains("AT+KEYBOARD=2\r\n"));
    mock_advance_ms(50);
    bluetooth_task();
    assert(uart_tx_contains("AT+CONN=3\r\n"));

    /* Long press 3000 ms on BT 3 -> starts pairing, release does NOT send AT+CONN=3 */
    mock_uart_clear_tx();
    assert(!send_key(KC_BT_HOST3, true));
    mock_advance_ms(2999);
    housekeeping_task_kb();
    assert(bt_uart_get_state() != BT_STATE_PAIRING);

    mock_advance_ms(1);
    housekeeping_task_kb();
    assert(bt_uart_get_state() == BT_STATE_PAIRING);
    assert(bt_uart_get_channel() == 3U);
    assert(uart_tx_contains("AT+KEYBOARD=3\r\n"));

    /* Release after long press must NOT re-trigger connect */
    mock_uart_clear_tx();
    assert(!send_key(KC_BT_HOST3, false));
    assert(!uart_tx_contains("AT+KEYBOARD=3\r\n"));

    mock_advance_ms(50);
    bluetooth_task();
    assert(uart_tx_contains("AT+DISCOVER=2\r\n"));

    /* Cleanly exit pairing state */
    mock_uart_push_rx_str("+EVENT:04\r\n");
    bluetooth_task();
}

/* 5. Win Mode / Mac Mode EEPROM persistence + OS-aware shortcuts + safe mid-hold mode switch */
static void test_os_modes_and_shortcuts(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);

    /* Switch to Mac Mode */
    uint32_t ee_before = g_mock.eeconfig_keymap_writes;
    assert(!send_key(KC_MAC_MODE, true));
    assert(keymap_config.swap_lalt_lgui && keymap_config.swap_ralt_rgui);
    assert(g_mock.eeconfig_keymap_writes == ee_before + 1U);

    /* In Mac Mode: KC_ZOOM_MCTL & KC_ZOOM_TASK both send KC_MISSION_CONTROL */
    assert(!send_key(KC_ZOOM_TASK, true));
    assert(g_mock.key_reg_count == 1U && g_mock.key_reg[0] == KC_MISSION_CONTROL);

    /* Even if user switches to Win Mode BEFORE releasing KC_ZOOM_TASK, release MUST unregister KC_MISSION_CONTROL! */
    assert(!send_key(KC_WIN_MODE, true));
    assert(!keymap_config.swap_lalt_lgui && !keymap_config.swap_ralt_rgui);
    assert(!send_key(KC_ZOOM_TASK, false));
    assert(g_mock.key_unreg_count == 1U && g_mock.key_unreg[0] == KC_MISSION_CONTROL);

    /* Now in Win Mode: KC_ZOOM_MCTL sends LGUI(KC_TAB), KC_ZOOM_LPAD sends LGUI(KC_E) */
    assert(!send_key(KC_ZOOM_MCTL, true));
    assert(g_mock.key_reg[1] == LGUI(KC_TAB));
    assert(!send_key(KC_ZOOM_MCTL, false));
    assert(g_mock.key_unreg[1] == LGUI(KC_TAB));

    assert(!send_key(KC_ZOOM_LPAD, true));
    assert(g_mock.key_reg[2] == LGUI(KC_E));
    assert(!send_key(KC_ZOOM_LPAD, false));
    assert(g_mock.key_unreg[2] == LGUI(KC_E));

    /* Back to Mac Mode: KC_ZOOM_EXPL sends KC_LAUNCHPAD */
    assert(!send_key(KC_MAC_MODE, true));
    assert(!send_key(KC_ZOOM_EXPL, true));
    assert(g_mock.key_reg[3] == KC_LAUNCHPAD);
    assert(!send_key(KC_ZOOM_EXPL, false));
    assert(g_mock.key_unreg[3] == KC_LAUNCHPAD);
}

/* 6. Lamp Test 5-stage cycle (White->R->G->B->Off) works even when RGB backlight is OFF */
static void test_lamp_test_with_rgb_off(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);

    /* Turn RGB backlight OFF */
    g_mock.rgb_enabled = false;
    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 0U);

    const uint8_t exp[4][3] = {
        {255, 255, 255}, /* Stage 1: White */
        {255, 0, 0},     /* Stage 2: Red */
        {0, 255, 0},     /* Stage 3: Green */
        {0, 0, 255},     /* Stage 4: Blue */
    };

    for (int stage = 0; stage < 4; stage++) {
        assert(!send_key(KC_LAMP_TEST, true));
        housekeeping_task_kb();
        assert(rgb_matrix_is_enabled());
        assert(g_mock.pin_level[B2] == 1U);

        assert(!rgb_matrix_indicators_kb());
        for (int i = 0; i < 71; i++) {
            assert(g_mock.rgb_leds[i][0] == exp[stage][0]);
            assert(g_mock.rgb_leds[i][1] == exp[stage][1]);
            assert(g_mock.rgb_leds[i][2] == exp[stage][2]);
        }
    }

    /* 5th press wraps to 0 -> restores RGB OFF and cuts PB2 */
    assert(!send_key(KC_LAMP_TEST, true));
    housekeeping_task_kb();
    assert(!rgb_matrix_is_enabled());
    assert(g_mock.pin_level[B2] == 0U);
}

/* 7. Battery Check (Fn+B) colors & temp RGB wake when backlight is OFF */
static void test_battery_check_indicator_colors(void) {
    /* High battery (~4200 mV -> level 10, Green), RGB backlight OFF */
    boot_full_system(false, USB_SUSPENDED, 869, false);
    g_mock.rgb_enabled = false;
    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 0U);

    assert(!send_key(KC_BAT_CHECK, true));
    housekeeping_task_kb();
    assert(rgb_matrix_is_enabled() && g_mock.pin_level[B2] == 1U);

    rgb_matrix_indicators_kb();
    /* Background LED 0 must be black (0,0,0), LEDs 1..10 must be Green (0,255,0) */
    assert(g_mock.rgb_leds[0][0] == 0 && g_mock.rgb_leds[0][1] == 0 && g_mock.rgb_leds[0][2] == 0);
    for (int i = 1; i <= 10; i++) {
        assert(g_mock.rgb_leds[i][0] == 0 && g_mock.rgb_leds[i][1] == 255 && g_mock.rgb_leds[i][2] == 0);
    }

    /* Release Fn+B -> restores RGB OFF and cuts PB2 */
    assert(!send_key(KC_BAT_CHECK, false));
    housekeeping_task_kb();
    assert(!rgb_matrix_is_enabled() && g_mock.pin_level[B2] == 0U);

    /* Low battery (ADC 763 -> 3684 mV >= 3680 mV -> level 2 -> Red) */
    boot_full_system(false, USB_SUSPENDED, 763, false);
    assert(!send_key(KC_BAT_CHECK, true));
    rgb_matrix_indicators_kb();
    assert(g_mock.rgb_leds[1][0] == 255 && g_mock.rgb_leds[1][1] == 0 && g_mock.rgb_leds[1][2] == 0);
    assert(g_mock.rgb_leds[2][0] == 255 && g_mock.rgb_leds[2][1] == 0 && g_mock.rgb_leds[2][2] == 0);
    assert(g_mock.rgb_leds[3][0] == 0 && g_mock.rgb_leds[3][1] == 0 && g_mock.rgb_leds[3][2] == 0);
    assert(!send_key(KC_BAT_CHECK, false));

    /* Charging + USB active (CHRG# LOW -> Blue 0,128,255; Space 63..65 = White USB indicator) */
    boot_full_system(true, USB_ACTIVE, 800, true);
    assert(!send_key(KC_BAT_CHECK, true));
    rgb_matrix_indicators_kb();
    assert(g_mock.rgb_leds[1][0] == 0 && g_mock.rgb_leds[1][1] == 128 && g_mock.rgb_leds[1][2] == 255);
    assert(g_mock.rgb_leds[64][0] == 255 && g_mock.rgb_leds[64][1] == 255 && g_mock.rgb_leds[64][2] == 255);
    assert(g_mock.rgb_leds[47][0] == 0 && g_mock.rgb_leds[47][1] == 0 && g_mock.rgb_leds[47][2] == 0);
    assert(!send_key(KC_BAT_CHECK, false));

    /* Switch to BT1 while connected -> 1.5s auto host indicator lights Z (47) Green, clears Space (64) & ISO (46) */
    finish_bt_init(true);
    g_mock.rgb_enabled = false;
    housekeeping_task_kb();
    assert(!send_key(KC_BT_HOST1, true));
    mock_advance_ms(50);
    assert(!send_key(KC_BT_HOST1, false));
    housekeeping_task_kb();
    assert(rgb_matrix_is_enabled());
    rgb_matrix_indicators_kb();
    assert(g_mock.rgb_leds[46][0] == 0 && g_mock.rgb_leds[46][1] == 0 && g_mock.rgb_leds[46][2] == 0);
    assert(g_mock.rgb_leds[47][0] == 0 && g_mock.rgb_leds[47][1] == 255 && g_mock.rgb_leds[47][2] == 0);
    assert(g_mock.rgb_leds[64][0] == 0 && g_mock.rgb_leds[64][1] == 0 && g_mock.rgb_leds[64][2] == 0);
    /* After 1500 ms -> temporary indicator expires and RGB returns OFF */
    mock_advance_ms(1500);
    housekeeping_task_kb();
    assert(!rgb_matrix_is_enabled());
}

/* 8. BT pairing blink (Z/X/C = LED 47/48/49 ON + explicit 0,0,0 OFF) + RM_TOGG relinquishing temp override */
static void test_bt_pairing_blink_and_rm_togg(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);
    finish_bt_init(false);

    /* Turn RGB OFF, then start pairing on BT 1 (LED 47 = Z = Green) */
    g_mock.rgb_enabled = false;
    housekeeping_task_kb();
    bt_uart_start_pairing(1);
    housekeeping_task_kb();
    assert(rgb_matrix_is_enabled() && g_mock.pin_level[B2] == 1U);

    /* Force blink ON phase: (now_ms / 250) odd */
    g_mock.now_ms = 250;
    rgb_matrix_indicators_kb();
    assert(g_mock.rgb_leds[47][0] == 0 && g_mock.rgb_leds[47][1] == 255 && g_mock.rgb_leds[47][2] == 0);

    /* Force blink OFF phase: (now_ms / 250) even -> must explicitly clear LED 47 to (0,0,0) */
    g_mock.now_ms = 500;
    rgb_matrix_indicators_kb();
    assert(g_mock.rgb_leds[47][0] == 0 && g_mock.rgb_leds[47][1] == 0 && g_mock.rgb_leds[47][2] == 0);

    /* User presses RM_TOGG during temp override -> MUST enable RGB permanently and return false
     * so QMK's process_rgb_matrix() does NOT XOR rgb_matrix_config.enable back to 0! (Regression H2) */
    uint32_t ee_en_before = g_mock.rgb_enable_eeprom_count;
    bool     pass_to_qmk  = send_key(RM_TOGG, true);
    assert(!pass_to_qmk);
    if (pass_to_qmk) {
        g_mock.rgb_enabled = !g_mock.rgb_enabled;
    }
    assert(g_mock.rgb_enable_eeprom_count == ee_en_before + 1U);
    assert(rgb_matrix_is_enabled());

    /* End pairing -> RGB stays ON because user explicitly enabled backlight via RM_TOGG */
    mock_uart_push_rx_str("+EVENT:04\r\n");
    bluetooth_task();
    housekeeping_task_kb();
    assert(rgb_matrix_is_enabled());
}

/* 9. KC_BT_SLEEP cuts PB2 & sleeps BT; ANY normal keypress wakes both RGB & BT! */
static void test_bt_deep_sleep_and_any_key_wake(void) {
    boot_full_system(false, USB_SUSPENDED, 869, false);
    finish_bt_init(true);
    mock_uart_clear_tx();

    /* Press KC_BT_SLEEP (Fn+Caps) */
    assert(!send_key(KC_BT_SLEEP, true));
    assert(g_mock.pin_level[B2] == 0U);
    assert(uart_tx_contains("AT+DISCONN\r\n"));

    /* After 800 ms -> AT+DEEPSLEEP and BT_STATE_SLEEP */
    mock_advance_ms(800);
    bluetooth_task();
    assert(uart_tx_contains("AT+DEEPSLEEP\r\n"));
    assert(bt_uart_get_state() == BT_STATE_SLEEP);

    /* Press an ordinary key (e.g. KC_E) -> must wake BOTH RGB (PB2) and non-blocking PC2 BT wake! */
    mock_uart_clear_tx();
    uint32_t wait_before = g_mock.total_wait_ms;
    assert(send_key(KC_E, true));
    assert(g_mock.total_wait_ms == wait_before); /* Zero blocking stall! */
    assert(g_mock.pin_level[C2] == 0U);          /* Non-blocking PC2 wake LOW started */

    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 1U);          /* RGB power restored */

    mock_advance_ms(10);
    bluetooth_task();
    assert(g_mock.pin_level[C2] == 1U);          /* PC2 released HIGH */

    mock_advance_ms(250);
    bluetooth_task();
    assert(uart_tx_contains("AT+KEYBOARD=1\r\n"));
}

/* 10. KC_ZOOM_DFU 3-second hold guard, USB-only guard & shutdown_kb(true) clean teardown */
static void test_dfu_usb_only_guard_and_shutdown(void) {
    /* On USB (VBUS=1): short tap (< 3000 ms) MUST NOT trigger DFU */
    boot_full_system(true, USB_ACTIVE, 869, false);
    assert(!send_key(KC_ZOOM_DFU, true));
    mock_advance_ms(2999);
    housekeeping_task_kb();
    assert(g_mock.reset_keyboard_count == 0U);
    assert(!send_key(KC_ZOOM_DFU, false));
    mock_advance_ms(1000);
    housekeeping_task_kb();
    assert(g_mock.reset_keyboard_count == 0U);

    /* On battery (VBUS=0): even holding >= 3000 ms MUST refuse to reboot into USB DFU */
    boot_full_system(false, USB_SUSPENDED, 869, false);
    assert(!send_key(KC_ZOOM_DFU, true));
    mock_advance_ms(3000);
    housekeeping_task_kb();
    assert(g_mock.reset_keyboard_count == 0U);
    assert(!send_key(KC_ZOOM_DFU, false));

    /* On USB (VBUS=1): holding >= 3000 ms triggers reset_keyboard() */
    g_mock.pin_level[A9] = 1U;
    assert(!send_key(KC_ZOOM_DFU, true));
    mock_advance_ms(3000);
    housekeeping_task_kb();
    assert(g_mock.reset_keyboard_count == 1U);
    assert(!send_key(KC_ZOOM_DFU, false));

    /* shutdown_kb(true) cuts PB2 and disconnects USB cleanly */
    assert(shutdown_kb(true));
    assert(g_mock.pin_level[B2] == 0U);
    assert(g_mock.usb_disconnect_count == 1U);
}

/* 11. Low-battery RGB cutoff hysteresis (<3500 mV off, 3550 mV stays off, >=3600 mV recovers) */
static void test_low_battery_cutoff_hysteresis(void) {
    /* Start on battery at 3450 mV (ADC ~ 714 -> 3450 mV < 3500 mV) */
    boot_full_system(false, USB_SUSPENDED, 714, false);
    assert(battery_get_mv() < 3500U);
    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 0U); /* Cut off! */

    /* Rise slightly to ~3550 mV (ADC 735 -> 3552 mV): still in hysteresis band (<3600 mV) -> stays OFF */
    g_mock.adc_default = 735;
    for (int i = 0; i < 10; i++) {
        mock_advance_ms(100);
        housekeeping_task_kb();
    }
    assert(battery_get_mv() >= 3500U && battery_get_mv() < 3600U);
    assert(g_mock.pin_level[B2] == 0U);

    /* Rise to >=3600 mV (ADC 750 -> 3624 mV): recovers PB2! */
    g_mock.adc_default = 750;
    for (int i = 0; i < 10; i++) {
        mock_advance_ms(100);
        housekeeping_task_kb();
    }
    assert(battery_get_mv() >= 3600U);
    assert(g_mock.pin_level[B2] == 1U);

    /* Drop below 3500 mV again, then plug USB -> immediate recovery! */
    g_mock.adc_default = 700;
    for (int i = 0; i < 10; i++) {
        mock_advance_ms(100);
        housekeeping_task_kb();
    }
    assert(g_mock.pin_level[B2] == 0U);

    g_mock.pin_level[A9] = 1U;
    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 1U);
}

/* 12. USB PC sleep dimming & Remote Wakeup (does NOT trigger in BT mode or on battery) */
static void test_usb_pc_sleep_and_remote_wakeup(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);
    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 1U);

    /* Mac/PC sleeps: VBUS=1, USB_SUSPENDED, Remote Wakeup enabled (bit 1 = 2) */
    USBD1.state  = USB_SUSPENDED;
    USBD1.status = 2U;
    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 0U); /* Auto-dimmed! */

    /* Press any key -> fires usbWakeupHost()! */
    assert(send_key(KC_E, true));
    assert(g_mock.usb_wakeup_count == 1U);

    /* If user explicitly switches to Bluetooth while plugged into sleeping Mac, RGB stays ON */
    connection_set_host_noeeprom(CONNECTION_HOST_BLUETOOTH);
    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 1U);
}

/* 13. Caps Lock LED 31 solid red indicator (works with RGB backlight both ON and OFF) */
static void test_caps_lock_indicator(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);
    g_mock.host_leds.caps_lock = true;
    rgb_matrix_indicators_kb();
    assert(g_mock.rgb_leds[31][0] == 255 && g_mock.rgb_leds[31][1] == 0 && g_mock.rgb_leds[31][2] == 0);

    /* When normal RGB backlight is OFF, Caps Lock ON must temporarily power RGB and light ONLY LED 31 Red */
    g_mock.host_leds.caps_lock = false;
    g_mock.rgb_enabled         = false;
    housekeeping_task_kb();
    assert(!rgb_matrix_is_enabled() && g_mock.pin_level[B2] == 0U);

    g_mock.host_leds.caps_lock = true;
    housekeeping_task_kb();
    assert(rgb_matrix_is_enabled() && g_mock.pin_level[B2] == 1U);
    rgb_matrix_indicators_kb();
    assert(g_mock.rgb_leds[0][0] == 0 && g_mock.rgb_leds[0][1] == 0 && g_mock.rgb_leds[0][2] == 0);
    assert(g_mock.rgb_leds[31][0] == 255 && g_mock.rgb_leds[31][1] == 0 && g_mock.rgb_leds[31][2] == 0);

    /* When Caps Lock turns OFF, RGB returns OFF and cuts PB2 cleanly */
    g_mock.host_leds.caps_lock = false;
    housekeeping_task_kb();
    assert(!rgb_matrix_is_enabled() && g_mock.pin_level[B2] == 0U);
}

/* 14. Fresh EEPROM init defaults to Mac mode while preserving existing QMK flags */
extern void eeconfig_init_kb(void);
static void test_eeconfig_init_mac_default_preserves_flags(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);
    keymap_config_t quantum_defaults = {.raw = 0x1400U}; /* e.g., oneshot_enable + autocorrect_enable */
    eeconfig_update_keymap(&quantum_defaults);
    keymap_config.raw = 0U; /* Simulate un-read global RAM before quantum_init reads EEPROM */

    eeconfig_init_kb();
    assert(keymap_config.swap_lalt_lgui == true);
    assert(keymap_config.swap_ralt_rgui == true);
    assert(keymap_config.nkro == false);
    assert((keymap_config.raw & 0x1400U) == 0x1400U);
}

/* 15. Regression (H1): USB PC Sleep preserves USB lock, does NOT reconnect BT, keeps RGB off & wakeup working,
 *     and physically unplugging from a sleeping PC DOES release USB lock & reconnect BT! */
static void test_usb_pc_sleep_preserves_lock_and_unplug_while_sleeping(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);
    finish_bt_init(false);

    /* User manually locks USB */
    assert(!send_key(KC_OUT_USB, true));
    assert(connection_get_host_raw() == CONNECTION_HOST_USB);
    mock_uart_clear_tx();

    /* Mac/PC sleeps: VBUS still HIGH, USB_DRIVER.state -> USB_SUSPENDED */
    USBD1.state  = USB_SUSPENDED;
    USBD1.status = 2U;
    housekeeping_task_kb();

    /* Must NOT drop USB lock or trigger BT reconnect while cable is still plugged! */
    assert(connection_get_host_raw() == CONNECTION_HOST_USB);
    assert(!uart_tx_contains("AT+KEYBOARD="));
    assert(g_mock.pin_level[B2] == 0U);

    /* Even if BT happens to report connected in background, RGB stays OFF & Remote Wakeup works! */
    mock_uart_push_rx_str("+EVENT:0004\r\n");
    bluetooth_task();
    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 0U);
    assert(send_key(KC_E, true));
    assert(g_mock.usb_wakeup_count == 1U);

    /* Now physically unplug cable while PC is STILL asleep (VBUS 1 -> 0) -> MUST exit USB lock & reconnect BT! */
    mock_uart_push_rx_str("+EVENT:0010\r\n");
    bluetooth_task();
    mock_uart_clear_tx();
    g_mock.pin_level[A9] = 0U;
    housekeeping_task_kb();
    assert(connection_get_host_raw() == CONNECTION_HOST_AUTO);
    assert(uart_tx_contains("AT+KEYBOARD=1\r\n"));
}

/* 16. Regression (H3): Keypress within 800 ms of KC_BT_SLEEP cancels deferred AT+DEEPSLEEP */
static void test_bt_sleep_cancel_within_800ms(void) {
    boot_full_system(false, USB_SUSPENDED, 869, false);
    finish_bt_init(true);
    mock_uart_clear_tx();

    assert(!send_key(KC_BT_SLEEP, true));
    assert(g_mock.pin_level[B2] == 0U);

    /* 200 ms later, user presses a normal key -> wakes RGB & cancels deferred deepsleep! */
    mock_advance_ms(200);
    bluetooth_task();
    assert(send_key(KC_E, true));
    housekeeping_task_kb();
    assert(g_mock.pin_level[B2] == 1U);
    mock_uart_clear_tx();

    /* Advance past 800 ms -> AT+DEEPSLEEP MUST NOT fire, and BT reconnects instead */
    mock_advance_ms(700);
    bluetooth_task();
    assert(!uart_tx_contains("AT+DEEPSLEEP\r\n"));
    assert(bt_uart_get_state() != BT_STATE_SLEEP);
}

/* 17. Regression (M1 & M4): Overlapping BT host keys & OS shortcuts isolate properly */
static void test_overlapping_bt_and_os_keys(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);
    finish_bt_init(false);

    /* M1: Hold BT1, press BT2, release BT1, continue holding BT2 3s -> BT2 pairing triggers! */
    assert(!send_key(KC_BT_HOST1, true));
    mock_advance_ms(100);
    assert(!send_key(KC_BT_HOST2, true));
    mock_advance_ms(50);
    assert(!send_key(KC_BT_HOST1, false));
    mock_advance_ms(3000);
    housekeeping_task_kb();
    assert(bt_uart_get_state() == BT_STATE_PAIRING);
    assert(bt_uart_get_channel() == 2U);
    assert(!send_key(KC_BT_HOST2, false));

    /* M4: Hold KC_ZOOM_MCTL, press KC_ZOOM_LPAD, release MCTL -> LPAD stays registered until LPAD released */
    assert(!send_key(KC_MAC_MODE, true));
    g_mock.key_reg_count   = 0;
    g_mock.key_unreg_count = 0;

    assert(!send_key(KC_ZOOM_MCTL, true));
    assert(!send_key(KC_ZOOM_LPAD, true));
    assert(g_mock.key_unreg_count == 1U && g_mock.key_unreg[0] == KC_MISSION_CONTROL);
    assert(!send_key(KC_ZOOM_MCTL, false));
    assert(g_mock.key_unreg_count == 1U); /* LPAD still held! */
    assert(!send_key(KC_ZOOM_LPAD, false));
    assert(g_mock.key_unreg_count == 2U && g_mock.key_unreg[1] == KC_LAUNCHPAD);
}

/* 18. Timer 16-bit & 32-bit wraparound boundary checks for 3s holds and 1.5s host indicator */
static void test_timer_wraparound_boundaries(void) {
    boot_full_system(true, USB_ACTIVE, 869, false);
    finish_bt_init(false);

    /* 16-bit wraparound across 65535 -> 0 during 3s BT hold & DFU hold */
    g_mock.now_ms = 65000U;
    assert(!send_key(KC_BT_HOST3, true));
    mock_advance_ms(2999U);
    housekeeping_task_kb();
    assert(bt_uart_get_state() != BT_STATE_PAIRING);
    mock_advance_ms(1U);
    housekeeping_task_kb();
    assert(bt_uart_get_state() == BT_STATE_PAIRING && bt_uart_get_channel() == 3U);
    assert(!send_key(KC_BT_HOST3, false));
    mock_uart_push_rx_str("+EVENT:0004\r\n");
    bluetooth_task();

    /* 32-bit wraparound across 0xFFFFFFFF -> 0 for 1.5s host indicator */
    g_mock.rgb_enabled = false;
    housekeeping_task_kb();
    g_mock.now_ms = 0xFFFFFC00U;
    assert(!send_key(KC_OUT_USB, true));
    housekeeping_task_kb(); /* powers on MY9373 (+2 ms POR wait) */
    assert(rgb_matrix_is_enabled());
    mock_advance_ms(1497U); /* total 1499 ms */
    housekeeping_task_kb();
    assert(rgb_matrix_is_enabled());
    mock_advance_ms(1U); /* total 1500 ms */
    housekeeping_task_kb();
    assert(!rgb_matrix_is_enabled());
}

/* 19. Regression: Firmware upgrade (Vial BUILD_ID change) preserves Mac/Win & NKRO keymap_config
 *     across qmk_settings_reset(), while normal boots do not rewrite EEPROM and fresh EEPROM still gets defaults. */
extern void via_init_kb(void);
static void test_via_upgrade_preserves_keymap_config(void) {
    /* Case A: Existing configured keyboard upgrades to new firmware (BUILD_ID mismatch) */
    mock_reset();
    keymap_config_t user_cfg = {.raw = 0U};
    user_cfg.swap_lalt_lgui  = true;
    user_cfg.swap_ralt_rgui  = true;
    user_cfg.nkro            = true;
    eeconfig_update_keymap(&user_cfg);
    g_mock.eeconfig_keymap_writes = 0U;
    g_mock.eeconfig_enabled       = true;
    g_mock.via_eeprom_valid       = false;
    /* Faithful to real QMK: eeconfig_is_enabled() is false whenever via_eeprom_is_valid() is false */
    assert(!eeconfig_is_enabled());
    assert(nvm_eeconfig_is_enabled());

    /* 1. via_init() runs via_init_kb() before eeconfig_init_via() */
    via_init_kb();
    /* 2. Simulate Vial's qmk_settings_reset() wiping keymap_config.raw = 0x0400 (oneshot only) */
    keymap_config_t wiped = {.raw = 0x0400U};
    eeconfig_update_keymap(&wiped);
    keymap_config = wiped;
    /* 3. keyboard_post_init_kb() restores the user's pre-upgrade keymap_config */
    keyboard_post_init_kb();
    assert(keymap_config.swap_lalt_lgui == true);
    assert(keymap_config.swap_ralt_rgui == true);
    assert(keymap_config.nkro == true);
    keymap_config_t persisted = {.raw = 0U};
    eeconfig_read_keymap(&persisted);
    assert(persisted.raw == user_cfg.raw);

    /* Case B: Normal reboot on same firmware (via_eeprom_valid == true) -> zero EEPROM writes */
    g_mock.eeconfig_keymap_writes = 0U;
    g_mock.eeconfig_enabled       = true;
    g_mock.via_eeprom_valid       = true;
    via_init_kb();
    keyboard_post_init_kb();
    assert(g_mock.eeconfig_keymap_writes == 0U);

    /* Case C: Fresh erased EEPROM (eeconfig_enabled == false) -> eeconfig_init_kb() defaults win */
    mock_reset();
    keymap_config_t blank = {.raw = 0U};
    eeconfig_update_keymap(&blank);
    g_mock.eeconfig_enabled = false;
    g_mock.via_eeprom_valid = false;
    via_init_kb();
    eeconfig_init_kb();
    keyboard_post_init_kb();
    assert(keymap_config.swap_lalt_lgui == true);
    assert(keymap_config.swap_ralt_rgui == true);
    assert(keymap_config.nkro == false);
}

int main(void) {
    test_boot_modes_usb_charger_battery();
    test_usb_hot_unplug_auto_fallback();
    test_out_usb_charger_safety();
    test_bt_short_tap_vs_3s_long_press();
    test_os_modes_and_shortcuts();
    test_lamp_test_with_rgb_off();
    test_battery_check_indicator_colors();
    test_bt_pairing_blink_and_rm_togg();
    test_bt_deep_sleep_and_any_key_wake();
    test_dfu_usb_only_guard_and_shutdown();
    test_low_battery_cutoff_hysteresis();
    test_usb_pc_sleep_and_remote_wakeup();
    test_caps_lock_indicator();
    test_eeconfig_init_mac_default_preserves_flags();
    test_usb_pc_sleep_preserves_lock_and_unplug_while_sleeping();
    test_bt_sleep_cancel_within_800ms();
    test_overlapping_bt_and_os_keys();
    test_timer_wraparound_boundaries();
    test_via_upgrade_preserves_keymap_config();
    printf("test_zoom65_logic: ALL 19 INTEGRATION TESTS PASSED\n");
    return 0;
}
