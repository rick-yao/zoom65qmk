// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "mock_env.h"

#include <assert.h>
#include <string.h>

mock_gpio_regs_t mock_gpioa_regs;
mock_crm_regs_t  mock_crm_regs;
mock_spi_regs_t  mock_spi1_regs;
mock_tmr_regs_t  mock_tmr1_regs;
SerialDriver     SD2;
PWMDriver        PWMD1;
GPTDriver        GPTD3;
USBDriver        USBD1;
keymap_config_t  keymap_config;
mock_state_t     g_mock;

static void mock_usb_send_raw_hid(uint8_t *data, uint8_t length) {
    g_mock.raw_hid_send_count++;
    g_mock.raw_hid_last_len = length;
    if (data != NULL && length > 0 && length <= sizeof(g_mock.raw_hid_last)) {
        memcpy(g_mock.raw_hid_last, data, length);
    }
}

static host_driver_t mock_usb_driver = {
    .keyboard_leds = NULL,
    .send_keyboard = NULL,
    .send_nkro     = NULL,
    .send_mouse    = NULL,
    .send_extra    = NULL,
    .send_raw_hid  = mock_usb_send_raw_hid,
};

void mock_reset(void) {
    memset(&g_mock, 0, sizeof(g_mock));
    memset(&mock_gpioa_regs, 0, sizeof(mock_gpioa_regs));
    memset(&mock_crm_regs, 0, sizeof(mock_crm_regs));
    memset(&mock_spi1_regs, 0, sizeof(mock_spi1_regs));
    memset(&mock_tmr1_regs, 0, sizeof(mock_tmr1_regs));
    memset(&keymap_config, 0, sizeof(keymap_config));

    /* Pre-populate non-RGB GPIOA config nibbles with recognizable sentinels
     * so tests can assert ISR bitfield writes NEVER touch adjacent pins! */
    mock_gpioa_regs.CFGLR = 0x44B43B48U; /* PA0=8, PA2=B, PA3=4, PA4=3, PA5=B, PA7=B */
    mock_gpioa_regs.CFGHR = 0x8444434BU; /* PA8=B, PA10=3, PA15=8 */

    /* SPI1 TX buffer always ready, never busy in mock */
    mock_spi1_regs.STS = SPI_STS_TDBE;

    USBD1.state  = USB_READY;
    USBD1.status = 0U;

    g_mock.conn_desired     = CONNECTION_HOST_AUTO;
    g_mock.rgb_enabled      = true;
    g_mock.eeconfig_enabled = true;
    g_mock.via_eeprom_valid = true;
    /* Default pins HIGH like GENERIC_AT32_F415XX board.h pull-ups */
    for (size_t i = 0; i < MOCK_PIN_COUNT; ++i) {
        g_mock.pin_level[i] = 1U;
        g_mock.pin_mode[i]  = PAL_MODE_INPUT_PULLUP;
    }
}

void mock_advance_ms(uint32_t delta_ms) {
    g_mock.now_ms += delta_ms;
}

void mock_uart_push_rx_msg(msg_t m) {
    size_t next = (g_mock.uart_rx_head + 1U) % MOCK_UART_RX_CAP;
    assert(next != g_mock.uart_rx_tail);
    g_mock.uart_rx[g_mock.uart_rx_head] = m;
    g_mock.uart_rx_head                 = next;
}

void mock_uart_push_rx_str(const char *s) {
    while (*s != '\0') {
        mock_uart_push_rx_msg((msg_t)(uint8_t)(*s++));
    }
}

void mock_uart_clear_tx(void) {
    g_mock.uart_tx_len = 0U;
    memset(g_mock.uart_tx, 0, sizeof(g_mock.uart_tx));
}

void mock_adc_push(int16_t sample) {
    size_t next = (g_mock.adc_queue_head + 1U) % MOCK_ADC_QUEUE_CAP;
    assert(next != g_mock.adc_queue_tail);
    g_mock.adc_queue[g_mock.adc_queue_head] = sample;
    g_mock.adc_queue_head                   = next;
}

void osalSysLock(void) {
    g_mock.lock_depth++;
    g_mock.lock_calls++;
}

void osalSysUnlock(void) {
    assert(g_mock.lock_depth > 0);
    g_mock.lock_depth--;
}

void osalSysLockFromISR(void) {
    g_mock.isr_lock_depth++;
    g_mock.isr_lock_calls++;
}

void osalSysUnlockFromISR(void) {
    assert(g_mock.isr_lock_depth > 0);
    g_mock.isr_lock_depth--;
}

static void record_pin_event(pin_t pin, uint8_t level) {
    if (g_mock.record_pin_events && g_mock.pin_event_count < MOCK_PIN_EVENTS_CAP) {
        g_mock.pin_events[g_mock.pin_event_count].pin     = pin;
        g_mock.pin_events[g_mock.pin_event_count].level   = level;
        g_mock.pin_events[g_mock.pin_event_count].time_ms = g_mock.now_ms;
        g_mock.pin_event_count++;
    }
}

void palSetLine(ioline_t line) {
    assert(line < MOCK_PIN_COUNT);
    uint8_t prev = g_mock.pin_level[line];
    g_mock.pin_level[line] = 1U;
    record_pin_event(line, 1U);

    if (line == A4 && prev == 0U) {
        g_mock.le_pulse_count++;
    }
    /* Detect manual 5-clock global latch rising edges on PA5 while PA4 (LE) == 1
     * and PA5 mode nibble in GPIOA->CFGLR is 0x3 (GPIO output push-pull) */
    if (line == A5 && prev == 0U && g_mock.pin_level[A4] == 1U &&
        (((mock_gpioa_regs.CFGLR >> 20U) & 0xFU) == 0x3U)) {
        g_mock.latch_sck_edges++;
    }
}

void palClearLine(ioline_t line) {
    assert(line < MOCK_PIN_COUNT);
    g_mock.pin_level[line] = 0U;
    record_pin_event(line, 0U);
}

void palSetLineMode(ioline_t line, iomode_t mode) {
    assert(line < MOCK_PIN_COUNT);
    g_mock.pin_mode[line] = mode;

    /* Mirror GPIOA mode into mock GPIOA->CFGLR/CFGHR just like AT32 hal_pal_lld.c */
    if (line < 16U) {
        uint32_t cfg = 4U;
        if (mode == PAL_MODE_OUTPUT_PUSHPULL) {
            cfg = 0x3U;
        } else if (mode == PAL_MODE_AT32_MUX_PUSHPULL) {
            cfg = 0xBU;
        } else if (mode == PAL_MODE_INPUT_PULLUP || mode == PAL_MODE_INPUT_PULLDOWN) {
            cfg = 0x8U;
        } else if (mode == PAL_MODE_INPUT_ANALOG) {
            cfg = 0x0U;
        }
        if (line < 8U) {
            uint32_t sh = (uint32_t)line * 4U;
            mock_gpioa_regs.CFGLR = (mock_gpioa_regs.CFGLR & ~(0xFU << sh)) | (cfg << sh);
        } else {
            uint32_t sh = (uint32_t)(line - 8U) * 4U;
            mock_gpioa_regs.CFGHR = (mock_gpioa_regs.CFGHR & ~(0xFU << sh)) | (cfg << sh);
        }
    }
}

uint8_t palReadLine(ioline_t line) {
    assert(line < MOCK_PIN_COUNT);
    return g_mock.pin_level[line];
}

void gpio_set_pin_input(pin_t pin) {
    palSetLineMode(pin, PAL_MODE_INPUT);
}

void gpio_set_pin_input_high(pin_t pin) {
    palSetLineMode(pin, PAL_MODE_INPUT_PULLUP);
}

void gpio_set_pin_output_push_pull(pin_t pin) {
    palSetLineMode(pin, PAL_MODE_OUTPUT_PUSHPULL);
}

void nvicEnableVector(uint32_t n, uint32_t prio) {
    if (n == AT32_TMR1_OVF_TMR10_NUMBER) {
        g_mock.tmr1_irq_enabled         = true;
        g_mock.tmr1_irq_prio            = prio;
        g_mock.tmr1_irq_enable_le_count = g_mock.le_pulse_count;
    }
}

void nvicDisableVector(uint32_t n) {
    if (n == AT32_TMR1_OVF_TMR10_NUMBER) {
        g_mock.tmr1_irq_enabled = false;
    }
}

void nvicClearPending(uint32_t n) {
    if (n == AT32_TMR1_OVF_TMR10_NUMBER) {
        g_mock.tmr1_irq_clear_count++;
    }
}

void gpio_write_pin_high(pin_t pin) {
    palSetLine(pin);
}

void gpio_write_pin_low(pin_t pin) {
    palClearLine(pin);
}

uint8_t gpio_read_pin(pin_t pin) {
    return palReadLine(pin);
}

uint16_t timer_read(void) {
    return (uint16_t)(g_mock.now_ms & 0xFFFFU);
}

uint32_t timer_read32(void) {
    return g_mock.now_ms;
}

uint16_t timer_elapsed(uint16_t last) {
    return (uint16_t)(timer_read() - last);
}

uint32_t timer_elapsed32(uint32_t last) {
    return (uint32_t)(g_mock.now_ms - last);
}

void wait_ms(uint16_t ms) {
    g_mock.now_ms += ms;
    g_mock.total_wait_ms += ms;
}

void sdStart(SerialDriver *sdp, const SerialConfig *config) {
    (void)sdp;
    g_mock.sd_started = true;
    g_mock.sd_baud    = config ? config->speed : 0U;
}

size_t sdWriteTimeout(SerialDriver *sdp, const uint8_t *bp, size_t n, sysinterval_t timeout) {
    (void)sdp;
    (void)timeout;
    size_t avail = MOCK_UART_TX_CAP - g_mock.uart_tx_len;
    size_t copy  = n < avail ? n : avail;
    if (copy > 0U) {
        memcpy(g_mock.uart_tx + g_mock.uart_tx_len, bp, copy);
        g_mock.uart_tx_len += copy;
    }
    return copy;
}

msg_t sdGetTimeout(SerialDriver *sdp, sysinterval_t timeout) {
    (void)sdp;
    (void)timeout;
    if (g_mock.uart_rx_head == g_mock.uart_rx_tail) {
        return Q_TIMEOUT;
    }
    msg_t v            = g_mock.uart_rx[g_mock.uart_rx_tail];
    g_mock.uart_rx_tail = (g_mock.uart_rx_tail + 1U) % MOCK_UART_RX_CAP;
    return v;
}

void pwmStart(PWMDriver *pwmp, const PWMConfig *config) {
    (void)pwmp;
    g_mock.pwm_running = true;
    g_mock.pwm_freq    = config ? config->frequency : 0U;
    g_mock.pwm_period  = config ? config->period : 0U;
}

void pwmStop(PWMDriver *pwmp) {
    (void)pwmp;
    g_mock.pwm_running = false;
}

void pwmEnableChannel(PWMDriver *pwmp, uint32_t channel, uint32_t width) {
    (void)pwmp;
    (void)channel;
    g_mock.pwm_duty = width;
}

void pwmDisableChannel(PWMDriver *pwmp, uint32_t channel) {
    (void)pwmp;
    (void)channel;
    g_mock.pwm_duty = 0U;
}

void gptStart(GPTDriver *gptp, const GPTConfig *config) {
    (void)gptp;
    g_mock.gpt_freq = config ? config->frequency : 0U;
    g_mock.gpt_cb   = config ? config->callback : NULL;
}

void gptStop(GPTDriver *gptp) {
    (void)gptp;
    g_mock.gpt_running = false;
}

void gptStartContinuous(GPTDriver *gptp, uint32_t interval) {
    (void)gptp;
    g_mock.gpt_running  = true;
    g_mock.gpt_interval = interval;
}

void gptStopTimer(GPTDriver *gptp) {
    (void)gptp;
    g_mock.gpt_running = false;
}

adc_mux pinToMux(pin_t pin) {
    adc_mux m = {.input = (uint8_t)(pin == C3 ? 13U : 0U), .adc = 0U};
    return m;
}

int16_t analogReadPin(pin_t pin) {
    g_mock.analog_read_pin_count++;
    palSetLineMode(pin, PAL_MODE_INPUT_ANALOG);
    return adc_read(pinToMux(pin));
}

int16_t adc_read(adc_mux mux) {
    (void)mux;
    g_mock.adc_read_count++;
    if (g_mock.adc_queue_head != g_mock.adc_queue_tail) {
        int16_t v           = g_mock.adc_queue[g_mock.adc_queue_tail];
        g_mock.adc_queue_tail = (g_mock.adc_queue_tail + 1U) % MOCK_ADC_QUEUE_CAP;
        return v;
    }
    return g_mock.adc_default;
}

__attribute__((weak)) bool bluetooth_is_connected(void) {
    return g_mock.bt_connected_override;
}

connection_host_t connection_get_host_raw(void) {
    return g_mock.conn_desired;
}

connection_host_t connection_get_host(void) {
    if (g_mock.conn_desired == CONNECTION_HOST_AUTO) {
        if (usb_connected_state()) {
            return CONNECTION_HOST_USB;
        }
        bool bt_conn = g_mock.use_bt_connected_override ? g_mock.bt_connected_override : bluetooth_is_connected();
        if (bt_conn) {
            return CONNECTION_HOST_BLUETOOTH;
        }
        return CONNECTION_HOST_NONE;
    }
    return g_mock.conn_desired;
}

void connection_set_host_noeeprom(connection_host_t host) {
    g_mock.conn_desired = host;
}

bool usb_connected_state(void) {
    return USBD1.state == USB_ACTIVE;
}

void usb_disconnect(void) {
    g_mock.usb_disconnect_count++;
    USBD1.state = USB_STOP;
}

void usbWakeupHost(USBDriver *usbp) {
    (void)usbp;
    g_mock.usb_wakeup_count++;
}

host_driver_t *host_get_driver(void) {
    return &mock_usb_driver;
}

led_t host_keyboard_led_state(void) {
    return g_mock.host_leds;
}

static keymap_config_t s_mock_eeconfig_keymap = {.raw = 0};

bool nvm_eeconfig_is_enabled(void) {
    return g_mock.eeconfig_enabled;
}

bool eeconfig_is_enabled(void) {
    return g_mock.eeconfig_enabled && g_mock.via_eeprom_valid;
}

bool via_eeprom_is_valid(void) {
    return g_mock.via_eeprom_valid;
}

void eeconfig_read_keymap(keymap_config_t *cfg) {
    if (cfg != NULL) {
        *cfg = s_mock_eeconfig_keymap;
    }
}

void eeconfig_update_keymap(const keymap_config_t *cfg) {
    if (cfg != NULL) {
        s_mock_eeconfig_keymap = *cfg;
    }
    g_mock.eeconfig_keymap_writes++;
}

void clear_keyboard(void) {
    g_mock.clear_keyboard_count++;
}

void reset_keyboard(void) {
    g_mock.reset_keyboard_count++;
}

void register_code16(uint16_t kc) {
    if (g_mock.key_reg_count < MOCK_KEY_EVENTS_CAP) {
        g_mock.key_reg[g_mock.key_reg_count++] = kc;
    }
}

void unregister_code16(uint16_t kc) {
    if (g_mock.key_unreg_count < MOCK_KEY_EVENTS_CAP) {
        g_mock.key_unreg[g_mock.key_unreg_count++] = kc;
    }
}

bool rgb_matrix_is_enabled(void) {
    return g_mock.rgb_enabled;
}

void rgb_matrix_enable(void) {
    g_mock.rgb_enabled = true;
    g_mock.rgb_enable_eeprom_count++;
}

void rgb_matrix_enable_noeeprom(void) {
    g_mock.rgb_enabled = true;
}

void rgb_matrix_disable_noeeprom(void) {
    g_mock.rgb_enabled = false;
}

void rgb_matrix_set_color(int index, uint8_t r, uint8_t g, uint8_t b) {
    if (index >= 0 && index < 71) {
        g_mock.rgb_leds[index][0] = r;
        g_mock.rgb_leds[index][1] = g;
        g_mock.rgb_leds[index][2] = b;
    }
}

void rgb_matrix_set_color_all(uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 0; i < 71; ++i) {
        g_mock.rgb_leds[i][0] = r;
        g_mock.rgb_leds[i][1] = g;
        g_mock.rgb_leds[i][2] = b;
    }
}

void eeconfig_init_user(void) {}
void keyboard_pre_init_user(void) {}
void keyboard_post_init_user(void) {}
void housekeeping_task_user(void) {}
void suspend_power_down_user(void) {}
void suspend_wakeup_init_user(void) {}
bool shutdown_user(bool jump_to_bootloader) {
    (void)jump_to_bootloader;
    return true;
}
bool process_record_user(uint16_t keycode, keyrecord_t *record) {
    (void)keycode;
    (void)record;
    return true;
}
bool rgb_matrix_indicators_user(void) {
    return true;
}
