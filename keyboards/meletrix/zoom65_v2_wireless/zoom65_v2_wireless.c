// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "zoom65_v2_wireless.h"
#include "blackbox.h"
#include "bt_uart.h"
#include "battery.h"
#include "connection.h"
#include "my9373_rgb.h"
#include "usb_main.h"
#include "usb_util.h"
#include "wait.h"
#ifdef VIA_ENABLE
#    include "nvm_eeconfig.h"
#endif

#define BT_PAIR_HOLD_MS     3000U
#define DFU_HOLD_MS         3000U
#define HOST_INDICATOR_MS   1500U
#define BAT_LOW_CUTOFF_MV   3500U
#define BAT_LOW_RECOVER_MV  3600U
#define USB_REMOTE_WAKE_BIT 2U
/* Physical MY9373 LED indices verified against stock table @0x080163e8 / @0x08016454:
 * LED 46 is the ISO Left-Shift extra key (unpopulated on ANSI); Z/X/C are LED 47/48/49. */
#define ZOOM65_LED_CAPS     31U
#define ZOOM65_LED_BT1      47U
#define ZOOM65_LED_BT2      48U
#define ZOOM65_LED_BT3      49U

static uint8_t  bt_hold_channel       = 0;
static uint16_t bt_hold_timer         = 0;
static bool     bt_pair_triggered     = false;
static bool     dfu_hold_active       = false;
static uint16_t dfu_hold_timer        = 0;
static bool     dfu_jump_triggered    = false;
static bool     bat_check_active      = false;
static bool     host_indicator_active = false;
static uint32_t host_indicator_timer  = 0;
static bool     prev_usb_enumerated   = false;
static bool     usb_was_enumerated    = false;
static uint8_t  prev_usb_drv_state    = 0xFFU;
static bool     prev_rgb_power_req    = true;
static bool     low_bat_rgb_cutoff    = false;
static bool     bt_sleep_rgb_off      = false;
static uint8_t  lamp_test_stage       = 0; /* 0=off, 1=White, 2=Red, 3=Green, 4=Blue */
static bool     indicator_temp_rgb_on = false;
static uint16_t active_os_keycode     = KC_NO;
static uint16_t active_os_source_kc   = KC_NO;
#ifdef VIA_ENABLE
static bool            restore_keymap_after_via_reset = false;
static keymap_config_t preserved_keymap_config;
#endif

static void zoom65_trigger_host_indicator(void) {
    host_indicator_active = true;
    host_indicator_timer  = timer_read32();
}

static bool zoom65_is_usb_pc_asleep(void) {
    /* Only treat USB_SUSPENDED as a sleeping host PC if USB actually enumerated since VBUS rose
     * AND the user did not manually switch output to Bluetooth.
     * Prevents dumb wall chargers (never enumerated) from dimming RGB, AND prevents a background
     * BT link from relighting RGB or disabling USB Remote Wakeup while the Mac/PC sleeps! */
    return battery_is_usb_present() &&
           usb_was_enumerated &&
           (USB_DRIVER.state == USB_SUSPENDED) &&
           (connection_get_host_raw() != CONNECTION_HOST_BLUETOOTH);
}

static bool zoom65_is_mac_mode(void) {
    return keymap_config.swap_lalt_lgui;
}

static void zoom65_set_os_mode(bool mac_mode) {
    keymap_config.swap_lalt_lgui = mac_mode;
    keymap_config.swap_ralt_rgui = mac_mode;
    eeconfig_update_keymap(&keymap_config);
    clear_keyboard();
    blackbox_log(BB_EVT_OS_MODE, mac_mode ? 1U : 0U, 0U);
}

void eeconfig_init_kb(void) {
    /* Read defaults written by eeconfig_init_quantum() first so oneshot_enable / autocorrect_enable
     * are preserved, then default fresh EEPROM to Mac layout + standard 6KRO (NKRO OFF, avoiding
     * macOS Caps Lock input-source switch conflicts; users can still enable NKRO in Vial if needed). */
#ifdef VIA_ENABLE
    restore_keymap_after_via_reset = false;
#endif
    eeconfig_read_keymap(&keymap_config);
    keymap_config.swap_lalt_lgui = true;
    keymap_config.swap_ralt_rgui = true;
    keymap_config.nkro           = false;
    eeconfig_update_keymap(&keymap_config);
    eeconfig_init_user();
}

#ifdef VIA_ENABLE
void via_init_kb(void) {
    /* Vial generates a fresh random BUILD_ID on every compile. On firmware upgrades where
     * core EECONFIG magic is already initialized (check nvm_eeconfig_is_enabled(), NOT
     * eeconfig_is_enabled() which also requires via_eeprom_is_valid()), via_init() calls
     * eeconfig_init_via() -> dynamic_keymap_reset() -> qmk_settings_reset(), which zeroes
     * keymap_config.raw (clearing Mac swap_lalt_lgui/swap_ralt_rgui and nkro) and marks
     * VIA valid before quantum_init() runs (so eeconfig_init_kb() will NOT run).
     * Snapshot the user's keymap_config here so keyboard_post_init_kb() restores it intact. */
    if (nvm_eeconfig_is_enabled() && !via_eeprom_is_valid()) {
        eeconfig_read_keymap(&preserved_keymap_config);
        restore_keymap_after_via_reset = true;
    } else {
        restore_keymap_after_via_reset = false;
    }
}
#endif

void keyboard_pre_init_kb(void) {
    /* Initialize / resume .noinit SRAM flight recorder first so every boot event is captured */
    blackbox_init();
    /* Immediately pull PB2 and all 5 active-high RGB row PMOS gates LOW before rgb_matrix_init() */
    my9373_early_gpio_safe();
    /* Initialize VBUS / CHRG# / ADC1 before rgb_matrix_init() */
    battery_init();
    keyboard_pre_init_user();
}

void keyboard_post_init_kb(void) {
#ifdef VIA_ENABLE
    if (restore_keymap_after_via_reset) {
        restore_keymap_after_via_reset = false;
        keymap_config                  = preserved_keymap_config;
        eeconfig_update_keymap(&keymap_config);
    }
#endif
    /* Use CONNECTION_HOST_AUTO by default so:
     * - Enumerated USB PC automatically uses USB (and Vial works out of the box)
     * - Unplugged OR plugged into a wall charger / power bank automatically uses Bluetooth */
    connection_set_host_noeeprom(CONNECTION_HOST_AUTO);
    prev_usb_enumerated   = usb_connected_state();
    usb_was_enumerated    = prev_usb_enumerated;
    prev_usb_drv_state    = (uint8_t)USB_DRIVER.state;
    prev_rgb_power_req    = true;
    low_bat_rgb_cutoff    = false;
    bt_sleep_rgb_off      = false;
    lamp_test_stage       = 0;
    bat_check_active      = false;
    indicator_temp_rgb_on = false;
    host_indicator_active = false;
    bt_hold_channel       = 0;
    bt_pair_triggered     = false;
    dfu_hold_active       = false;
    dfu_jump_triggered    = false;
    active_os_keycode     = KC_NO;
    active_os_source_kc   = KC_NO;

    blackbox_log(BB_EVT_BOOT,
                 (uint8_t)(((battery_is_usb_present() ? 1U : 0U) << 1) | (prev_usb_enumerated ? 1U : 0U)),
                 (uint16_t)blackbox_get_ram_store()->hdr.boot_count);

    if (!prev_usb_enumerated) {
        bt_uart_request_boot_reconnect();
    }

    keyboard_post_init_user();
}

void housekeeping_task_kb(void) {
    battery_task();

    bool usb_present      = battery_is_usb_present();
    bool usb_enumerated   = usb_connected_state();
    bool was_usb_attached = usb_was_enumerated;

    if (!usb_present) {
        usb_was_enumerated = false;
    } else if (usb_enumerated) {
        usb_was_enumerated = true;
    }

    if ((uint8_t)USB_DRIVER.state != prev_usb_drv_state) {
        prev_usb_drv_state = (uint8_t)USB_DRIVER.state;
        blackbox_log(BB_EVT_USB_STATE, prev_usb_drv_state, usb_present ? 1U : 0U);
    }

    /* Track true USB hot-unplug / host drop vs host PC sleep (VBUS=1, USB_SUSPENDED):
     * - Physical cable unplug (from awake OR sleeping PC): was_usb_attached && !usb_present
     * - Host-side disconnect on powered hub/KVM: prev_usb_enumerated && !usb_enumerated && state != USB_SUSPENDED
     * Never drop manual USB lock or auto-reconnect BT while plugged into a sleeping PC! */
    bool usb_physically_unplugged = was_usb_attached && !usb_present;
    bool usb_host_dropped         = prev_usb_enumerated && !usb_enumerated && (USB_DRIVER.state != USB_SUSPENDED);
    if (usb_physically_unplugged || usb_host_dropped) {
        clear_keyboard();
        if (connection_get_host_raw() == CONNECTION_HOST_USB) {
            connection_set_host_noeeprom(CONNECTION_HOST_AUTO);
            blackbox_log(BB_EVT_HOST_SWITCH, (uint8_t)CONNECTION_HOST_AUTO, (uint16_t)connection_get_host());
        }
        bt_uart_request_boot_reconnect();
    }
    prev_usb_enumerated = usb_enumerated;

    /* Automatically update MY9373 battery current-limit mode (1/3 scale on battery) */
    my9373_set_battery_mode(!usb_present);

    /* Low-battery RGB cutoff with hysteresis (prevent LiPo brown-out during Flash writes) */
    uint16_t bat_mv = battery_get_mv();
    bool     prev_low = low_bat_rgb_cutoff;
    if (usb_present || battery_is_charging()) {
        low_bat_rgb_cutoff = false;
    } else if (bat_mv > 0U && bat_mv < BAT_LOW_CUTOFF_MV) {
        low_bat_rgb_cutoff = true;
    } else if (bat_mv >= BAT_LOW_RECOVER_MV) {
        low_bat_rgb_cutoff = false;
    }
    if (low_bat_rgb_cutoff != prev_low) {
        blackbox_log(BB_EVT_BAT_LOW_CUTOFF, low_bat_rgb_cutoff ? 1U : 0U, bat_mv);
    }

#ifdef RGB_MATRIX_ENABLE
    if (host_indicator_active && timer_elapsed32(host_indicator_timer) >= HOST_INDICATOR_MS) {
        host_indicator_active = false;
    }

    /* Allow Lamp Test, Battery/Status Check (Fn+B), Host Switch flash, BT Pairing blink,
     * and Caps Lock indicator to light up cleanly even when normal RGB backlighting is OFF. */
    bool indicator_active = (lamp_test_stage != 0U) || bat_check_active || host_indicator_active ||
                            (bt_uart_get_state() == BT_STATE_PAIRING) ||
                            host_keyboard_led_state().caps_lock;
    bool usb_pc_asleep    = zoom65_is_usb_pc_asleep();

    if (indicator_active && !low_bat_rgb_cutoff && !bt_sleep_rgb_off && !usb_pc_asleep) {
        if (!rgb_matrix_is_enabled()) {
            indicator_temp_rgb_on = true;
            rgb_matrix_enable_noeeprom();
        }
    } else if (!indicator_active && indicator_temp_rgb_on) {
        indicator_temp_rgb_on = false;
        rgb_matrix_disable_noeeprom();
    }

    /* Gate PB2 RGB power rail + TMR1/TMR3 scan timers to eliminate idle drain */
    bool need_rgb_power = rgb_matrix_is_enabled() && !low_bat_rgb_cutoff && !bt_sleep_rgb_off && !usb_pc_asleep;
    if (need_rgb_power != prev_rgb_power_req) {
        prev_rgb_power_req = need_rgb_power;
        uint16_t reason    = (uint16_t)((usb_pc_asleep ? 1U : 0U) | (low_bat_rgb_cutoff ? 2U : 0U) |
                                     (bt_sleep_rgb_off ? 4U : 0U));
        blackbox_log(BB_EVT_RGB_POWER, need_rgb_power ? 1U : 0U, reason);
    }
    my9373_set_power(need_rgb_power);
#endif

    /* Handle 3-second long-press pairing for BT 1/2/3 */
    if (bt_hold_channel != 0 && !bt_pair_triggered) {
        if (timer_elapsed(bt_hold_timer) >= BT_PAIR_HOLD_MS) {
            bt_pair_triggered = true;
            bt_sleep_rgb_off  = false;
            clear_keyboard();
            connection_set_host_noeeprom(CONNECTION_HOST_BLUETOOTH);
            blackbox_log(BB_EVT_HOST_SWITCH, (uint8_t)CONNECTION_HOST_BLUETOOTH, (uint16_t)connection_get_host());
            bt_uart_start_pairing(bt_hold_channel);
        }
    }

    /* Handle 3-second long-press guard for KC_ZOOM_DFU (prevents accidental reboot on NKRO/chords) */
    if (dfu_hold_active && !dfu_jump_triggered) {
        if (timer_elapsed(dfu_hold_timer) >= DFU_HOLD_MS) {
            dfu_jump_triggered = true;
            dfu_hold_active    = false;
            /* Refuse to enter USB ROM DFU when unplugged so keyboard can never lock out on battery */
            bool usb_vbus = battery_is_usb_present();
            blackbox_log(BB_EVT_DFU_JUMP, usb_vbus ? 1U : 0U, usb_vbus ? 1U : 0U);
            if (usb_vbus) {
                reset_keyboard();
            }
        }
    }

    housekeeping_task_user();
}

void suspend_power_down_kb(void) {
    my9373_set_power(false);
    suspend_power_down_user();
}

void suspend_wakeup_init_kb(void) {
#ifdef RGB_MATRIX_ENABLE
    if (rgb_matrix_is_enabled() && !low_bat_rgb_cutoff && !bt_sleep_rgb_off) {
        my9373_set_power(true);
    }
#endif
    suspend_wakeup_init_user();
}

bool shutdown_kb(bool jump_to_bootloader) {
    if (!shutdown_user(jump_to_bootloader)) {
        return false;
    }
    /* Cleanly turn off PB2 + all 5 row PMOS switches before reset / ROM DFU jump */
    my9373_set_power(false);
    if (jump_to_bootloader) {
        usb_disconnect();
        wait_ms(50);
    }
    return true;
}

bool process_record_kb(uint16_t keycode, keyrecord_t *record) {
    if (!process_record_user(keycode, record)) {
        return false;
    }

    /* Wake sleeping USB host via Remote Wakeup when plugged in and suspended */
    if (record->event.pressed && zoom65_is_usb_pc_asleep()) {
        if (USB_DRIVER.status & USB_REMOTE_WAKE_BIT) {
            usbWakeupHost(&USB_DRIVER);
        }
    }

    /* Any keypress after KC_BT_SLEEP wakes RGB AND either cancels pending deepsleep (within 800 ms)
     * or wakes Bluetooth from BT_STATE_SLEEP. */
    if (record->event.pressed && keycode != KC_BT_SLEEP) {
        if (bt_sleep_rgb_off) {
            bt_sleep_rgb_off = false;
        }
        if (bt_uart_is_sleep_pending() &&
            keycode != KC_BT_HOST1 && keycode != KC_BT_HOST2 && keycode != KC_BT_HOST3) {
            if (!usb_connected_state()) {
                bt_uart_select_and_connect(bt_uart_get_channel());
            } else {
                bt_uart_cancel_deepsleep();
            }
        }
    }

    switch (keycode) {
        case RM_TOGG:
            /* If an indicator temporarily woke RGB while the user's backlight was OFF,
             * pressing RM_TOGG intends to turn RGB backlight ON (not let QMK XOR it back OFF). */
#ifdef RGB_MATRIX_ENABLE
            if (record->event.pressed && indicator_temp_rgb_on) {
                indicator_temp_rgb_on = false;
                rgb_matrix_enable();
                return false;
            }
#endif
            return true;
        case KC_ZOOM_MCTL:
        case KC_ZOOM_TASK:
        case KC_ZOOM_LPAD:
        case KC_ZOOM_EXPL: {
            if (record->event.pressed) {
                if (active_os_keycode != KC_NO) {
                    unregister_code16(active_os_keycode);
                }
                bool is_mac  = zoom65_is_mac_mode();
                bool is_mctl = (keycode == KC_ZOOM_MCTL || keycode == KC_ZOOM_TASK);
                if (is_mctl) {
                    active_os_keycode = is_mac ? KC_MISSION_CONTROL : LGUI(KC_TAB);
                } else {
                    active_os_keycode = is_mac ? KC_LAUNCHPAD : LGUI(KC_E);
                }
                active_os_source_kc = keycode;
                register_code16(active_os_keycode);
            } else if (active_os_keycode != KC_NO && keycode == active_os_source_kc) {
                unregister_code16(active_os_keycode);
                active_os_keycode   = KC_NO;
                active_os_source_kc = KC_NO;
            }
            return false;
        }
        case KC_WIN_MODE:
            if (record->event.pressed) {
                zoom65_set_os_mode(false);
            }
            return false;
        case KC_MAC_MODE:
            if (record->event.pressed) {
                zoom65_set_os_mode(true);
            }
            return false;
        case KC_LAMP_TEST:
            if (record->event.pressed) {
                lamp_test_stage = (uint8_t)((lamp_test_stage + 1U) % 5U);
            }
            return false;
        case KC_BT_HOST1:
        case KC_BT_HOST2:
        case KC_BT_HOST3: {
            uint8_t ch = (uint8_t)(keycode - KC_BT_HOST1 + 1);
            if (record->event.pressed) {
                bt_hold_channel   = ch;
                bt_hold_timer     = timer_read();
                bt_pair_triggered = false;
            } else if (bt_hold_channel == ch) {
                if (!bt_pair_triggered) {
                    clear_keyboard();
                    connection_set_host_noeeprom(CONNECTION_HOST_BLUETOOTH);
                    blackbox_log(BB_EVT_HOST_SWITCH, (uint8_t)CONNECTION_HOST_BLUETOOTH, (uint16_t)connection_get_host());
                    bt_uart_select_and_connect(ch);
                    zoom65_trigger_host_indicator();
                }
                bt_hold_channel   = 0;
                bt_pair_triggered = false;
            }
            return false;
        }
        case KC_OUT_USB:
            if (record->event.pressed) {
                clear_keyboard();
                /* Only lock to USB if actually enumerated with a host; otherwise stay AUTO
                 * so pressing Fn+Space on battery or a wall charger never drops keystrokes. */
                connection_host_t target = usb_connected_state() ? CONNECTION_HOST_USB : CONNECTION_HOST_AUTO;
                connection_set_host_noeeprom(target);
                blackbox_log(BB_EVT_HOST_SWITCH, (uint8_t)target, (uint16_t)connection_get_host());
                zoom65_trigger_host_indicator();
            }
            return false;
        case KC_BT_DISCONN:
            if (record->event.pressed) {
                bt_uart_disconnect();
            }
            return false;
        case KC_BT_SLEEP:
            if (record->event.pressed) {
                bt_uart_enter_deepsleep();
                bt_sleep_rgb_off = true;
                my9373_set_power(false);
            }
            return false;
        case KC_BAT_CHECK:
            bat_check_active = record->event.pressed;
            return false;
        case KC_ZOOM_DFU:
            if (record->event.pressed) {
                dfu_hold_active    = true;
                dfu_hold_timer     = timer_read();
                dfu_jump_triggered = false;
            } else {
                dfu_hold_active    = false;
                dfu_jump_triggered = false;
            }
            return false;
        default:
            break;
    }
    return true;
}

#ifdef RAW_ENABLE
void raw_hid_receive_kb(uint8_t *data, uint8_t length) {
    if (blackbox_handle_raw_hid(data, length,
                                battery_get_mv(),
                                (uint8_t)bt_uart_get_state(),
                                bt_uart_get_channel(),
                                (uint8_t)USB_DRIVER.state)) {
        return;
    }
    if (data != NULL && length > 0U) {
        data[0] = 0xFFU; /* VIA id_unhandled */
    }
}
#endif

#ifdef RGB_MATRIX_ENABLE
bool rgb_matrix_indicators_kb(void) {
    if (!rgb_matrix_indicators_user()) {
        return false;
    }

    /* Stock Lamp Test override: cycle White -> Red -> Green -> Blue across all 71 LEDs */
    if (lamp_test_stage != 0U) {
        uint8_t r = (lamp_test_stage == 1U || lamp_test_stage == 2U) ? 255U : 0U;
        uint8_t g = (lamp_test_stage == 1U || lamp_test_stage == 3U) ? 255U : 0U;
        uint8_t b = (lamp_test_stage == 1U || lamp_test_stage == 4U) ? 255U : 0U;
        rgb_matrix_set_color_all(r, g, b);
        return false;
    }

    /* Keep background black whenever RGB was temporarily woken for an indicator OR
     * whenever holding Fn+B (battery + USB/BT status check) so ONLY status keys light up. */
    if (indicator_temp_rgb_on || bat_check_active) {
        rgb_matrix_set_color_all(0, 0, 0);
    }

    /* Caps Lock indicator on Caps Lock key (LED index 31 -> Row 2, Col 0): solid Red */
    if (host_keyboard_led_state().caps_lock) {
        rgb_matrix_set_color(ZOOM65_LED_CAPS, 255, 0, 0);
    }

    /* Battery percentage indicator on number keys 1..0 (LED indices 1..10) when holding KC_BAT_CHECK */
    if (bat_check_active) {
        uint8_t level = battery_get_level_10(); // 0..10
        bool    chrg  = battery_is_charging();
        for (uint8_t i = 0; i < 10; i++) {
            uint8_t led_idx = 1 + i; // Row 0, Col 1..10 ('1'..'0')
            if (i < level) {
                if (chrg) {
                    rgb_matrix_set_color(led_idx, 0, 128, 255); // Blue when charging
                } else if (level <= 2) {
                    rgb_matrix_set_color(led_idx, 255, 0, 0);   // Red when low
                } else {
                    rgb_matrix_set_color(led_idx, 0, 255, 0);   // Green otherwise
                }
            } else {
                rgb_matrix_set_color(led_idx, 0, 0, 0);
            }
        }
    }

    /* Active output channel indicator (USB = Space White; BT1/2/3 = Z Green / X Blue / C Yellow)
     * Shown while holding Fn+B (KC_BAT_CHECK) OR for 1.5 s after switching USB <-> BT. */
    if (bat_check_active || host_indicator_active) {
        connection_host_t active_host = connection_get_host();
        bool              is_usb      = (active_host == CONNECTION_HOST_USB);
        if (is_usb) {
            rgb_matrix_set_color(63, 255, 255, 255); /* Space-L */
            rgb_matrix_set_color(64, 255, 255, 255); /* Space-M */
            rgb_matrix_set_color(65, 255, 255, 255); /* Space-R */
            rgb_matrix_set_color(ZOOM65_LED_BT1, 0, 0, 0);
            rgb_matrix_set_color(ZOOM65_LED_BT2, 0, 0, 0);
            rgb_matrix_set_color(ZOOM65_LED_BT3, 0, 0, 0);
        } else {
            rgb_matrix_set_color(63, 0, 0, 0);
            rgb_matrix_set_color(64, 0, 0, 0);
            rgb_matrix_set_color(65, 0, 0, 0);
            uint8_t ch = bt_uart_get_channel();
            if (ch >= 1U && ch <= 3U) {
                uint8_t led_idx   = (uint8_t)(ZOOM65_LED_BT1 + (ch - 1U));
                bool    connected = (bt_uart_get_state() == BT_STATE_CONNECTED);
                bool    lit       = connected || (((timer_read() / 250U) & 1U) != 0U);
                for (uint8_t idx = ZOOM65_LED_BT1; idx <= ZOOM65_LED_BT3; idx++) {
                    if (idx == led_idx && lit) {
                        if (ch == 1U) {
                            rgb_matrix_set_color(idx, 0, 255, 0);   /* Green (BT1 / Z) */
                        } else if (ch == 2U) {
                            rgb_matrix_set_color(idx, 0, 0, 255);   /* Blue (BT2 / X) */
                        } else {
                            rgb_matrix_set_color(idx, 255, 200, 0); /* Yellow (BT3 / C) */
                        }
                    } else {
                        rgb_matrix_set_color(idx, 0, 0, 0);
                    }
                }
            }
        }
    }

    /* Bluetooth pairing blink on Z / X / C (LED indices 47, 48, 49 -> Row 3, Col 3/4/5) */
    if (bt_uart_get_state() == BT_STATE_PAIRING) {
        uint8_t ch = bt_uart_get_channel();
        if (ch >= 1 && ch <= 3) {
            uint8_t led_idx = (uint8_t)(ZOOM65_LED_BT1 + (ch - 1));
            if ((timer_read() / 250) & 1) {
                if (ch == 1) {
                    rgb_matrix_set_color(led_idx, 0, 255, 0);   // Green (BT1 / Z)
                } else if (ch == 2) {
                    rgb_matrix_set_color(led_idx, 0, 0, 255);   // Blue (BT2 / X)
                } else {
                    rgb_matrix_set_color(led_idx, 255, 200, 0); // Yellow (BT3 / C)
                }
            } else {
                /* Explicitly clear LED on off-phase so blink is crisp over active RGB effects */
                rgb_matrix_set_color(led_idx, 0, 0, 0);
            }
        }
    }

    return true;
}
#endif
