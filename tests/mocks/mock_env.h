// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ============================================================================
 * AT32F415 / ChibiOS / QMK Host-Test Hardware Mock Environment
 * Allows compiling and executing unmodified production firmware .c files
 * (bt_uart.c, battery.c, my9373_rgb.c, zoom65_v2_wireless.c) under clang
 * with AddressSanitizer + UndefinedBehaviorSanitizer.
 * ============================================================================ */

#define STATIC_ASSERT(cond, msg) _Static_assert(cond, msg)
#define PROGMEM
#define NO_LED 255
#define MATRIX_ROWS 5
#define MATRIX_COLS 15
#ifndef RGB_MATRIX_ENABLE
#    define RGB_MATRIX_ENABLE
#endif
#ifndef RAW_ENABLE
#    define RAW_ENABLE
#endif
#ifndef BLUETOOTH_ENABLE
#    define BLUETOOTH_ENABLE
#endif
#ifndef VIA_ENABLE
#    define VIA_ENABLE
#endif

/* Pin encoding: port * 16 + pad */
typedef uint8_t pin_t;
typedef uint8_t ioline_t;
typedef uint8_t iomode_t;
typedef int32_t msg_t;
typedef uint32_t sysinterval_t;

enum {
    A0 = 0, A1, A2, A3, A4, A5, A6, A7, A8, A9, A10, A11, A12, A13, A14, A15,
    B0 = 16, B1, B2, B3, B4, B5, B6, B7, B8, B9, B10, B11, B12, B13, B14, B15,
    C0 = 32, C1, C2, C3, C4, C5, C6, C7, C8, C9, C10, C11, C12, C13, C14, C15,
    D0 = 48, D1, D2, D3, D4, D5, D6, D7, D8, D9, D10, D11, D12, D13, D14, D15,
    F0 = 64, F1, F2, F3, F4, F5, F6, F7, F8, F9, F10, F11, F12, F13, F14, F15,
    MOCK_PIN_COUNT = 80
};

/* ChibiOS PAL modes */
#define PAL_MODE_RESET            0U
#define PAL_MODE_INPUT            2U
#define PAL_MODE_INPUT_PULLUP     3U
#define PAL_MODE_INPUT_PULLDOWN   4U
#define PAL_MODE_INPUT_ANALOG     5U
#define PAL_MODE_OUTPUT_PUSHPULL  6U
#define PAL_MODE_AT32_MUX_PUSHPULL 16U

/* ChibiOS queue/time constants */
#define Q_OK           0
#define Q_TIMEOUT      (-1)
#define Q_RESET        (-2)
#define TIME_IMMEDIATE 0U
#define TIME_MS2I(ms)  ((sysinterval_t)(ms))

/* AT32F415 clocks & registers */
#define AT32_TMRCLK2            144000000U
#define USART_CTRL2_STOPBN1_BITS 0U
#define ADC_SAMPLE_239P5        7U

#define CRM_APB2EN_TMR1EN   (1U << 11)
#define CRM_APB2RST_TMR1RST (1U << 11)
#define CRM_APB2EN_SPI1EN   (1U << 12)
#define CRM_APB2RST_SPI1RST (1U << 12)

#define AT32_TMR_CTRL1_TMREN      (1U << 0)
#define AT32_TMR_CTRL1_OCMEN      (1U << 3)
#define AT32_TMR_CTRL1_PRBEN      (1U << 7)
#define AT32_TMR_IDEN_OVFIEN      (1U << 0)
#define AT32_TMR_ISTS_OVFIF       (1U << 0)
#define AT32_TMR_SWEVT_OVFSWTR    (1U << 0)
#define AT32_TMR_CM1_C1OBEN       (1U << 3)
#define AT32_TMR_CM1_C1OCTRL(n)   ((n) << 4)
#define AT32_TMR_CCTRL_C1EN       (1U << 0)
#define AT32_TMR_BRK_OEN          (1U << 15)

#define AT32_TMR1_OVF_TMR10_NUMBER  25U
#define AT32_TMR1_OVF_TMR10_HANDLER mock_tmr1_ovf_handler
#define OSAL_IRQ_HANDLER(id)        void id(void)
#define OSAL_IRQ_PROLOGUE()         do {} while (0)
#define OSAL_IRQ_EPILOGUE()         do {} while (0)

#define SPI_STS_TDBE       (1U << 1)
#define SPI_STS_BF         (1U << 7)
#define SPI_CTRL1_MSTEN    (1U << 2)
#define SPI_CTRL1_MDIV_0   (1U << 3)
#define SPI_CTRL1_MDIV_1   (1U << 4)
#define SPI_CTRL1_SPIEN    (1U << 6)
#define SPI_CTRL1_SWCSIL   (1U << 8)
#define SPI_CTRL1_SWCSEN   (1U << 9)
#define SPI_CTRL1_FBN      (1U << 11)

typedef struct {
    volatile uint32_t CFGLR;
    volatile uint32_t CFGHR;
} mock_gpio_regs_t;

typedef struct {
    volatile uint32_t APB2EN;
    volatile uint32_t APB2RST;
} mock_crm_regs_t;

typedef struct {
    volatile uint32_t CTRL1;
    volatile uint32_t CTRL2;
    volatile uint32_t STS;
    volatile uint32_t DT;
} mock_spi_regs_t;

typedef struct {
    volatile uint32_t CTRL1;
    volatile uint32_t CTRL2;
    volatile uint32_t STCTRL;
    volatile uint32_t IDEN;
    volatile uint32_t ISTS;
    volatile uint32_t SWEVT;
    volatile uint32_t CM1;
    volatile uint32_t CM2;
    volatile uint32_t CCTRL;
    volatile uint32_t CVAL;
    volatile uint32_t DIV;
    volatile uint32_t PR;
    volatile uint32_t RPR;
    volatile uint32_t CDT[4];
    volatile uint32_t BRK;
} mock_tmr_regs_t;

extern mock_gpio_regs_t mock_gpioa_regs;
extern mock_crm_regs_t  mock_crm_regs;
extern mock_spi_regs_t  mock_spi1_regs;
extern mock_tmr_regs_t  mock_tmr1_regs;

#define GPIOA     (&mock_gpioa_regs)
#define CRM       (&mock_crm_regs)
#define SPI1      (&mock_spi1_regs)
#define AT32_TMR1 (&mock_tmr1_regs)

void nvicEnableVector(uint32_t n, uint32_t prio);
void nvicDisableVector(uint32_t n);
void nvicClearPending(uint32_t n);

static inline void __NOP(void) {}

/* ChibiOS Serial / PWM / GPT drivers */
typedef struct {
    uint32_t speed;
    uint32_t ctrl1;
    uint32_t ctrl2;
    uint32_t ctrl3;
} SerialConfig;

typedef struct {
    int dummy;
} SerialDriver;

extern SerialDriver SD2;

typedef enum {
    PWM_OUTPUT_DISABLED    = 0,
    PWM_OUTPUT_ACTIVE_HIGH = 1,
} pwmmode_t;

typedef struct {
    pwmmode_t mode;
    void (*callback)(void *);
} PWMChannelConfig;

typedef struct {
    uint32_t         frequency;
    uint32_t         period;
    void (*callback)(void *);
    PWMChannelConfig channels[4];
    uint32_t         ctrl2;
    uint32_t         brk;
    uint32_t         iden;
} PWMConfig;

typedef struct {
    int dummy;
} PWMDriver;

extern PWMDriver PWMD1;

typedef struct GPTDriver GPTDriver;
typedef void (*gptcallback_t)(GPTDriver *gptp);

typedef struct {
    uint32_t      frequency;
    gptcallback_t callback;
    uint32_t      ctrl2;
    uint32_t      iden;
} GPTConfig;

struct GPTDriver {
    int dummy;
};

extern GPTDriver GPTD3;

/* ChibiOS USB driver mock */
typedef enum {
    USB_STOP      = 0,
    USB_READY     = 1,
    USB_SELECTED  = 2,
    USB_ACTIVE    = 3,
    USB_SUSPENDED = 4,
} usbstate_t;

typedef struct {
    usbstate_t state;
    uint16_t   status;
} USBDriver;

extern USBDriver USBD1;
#define USB_DRIVER USBD1

/* QMK types */
typedef struct {
    uint8_t input;
    uint8_t adc;
} adc_mux;

typedef enum connection_host_t {
    CONNECTION_HOST_AUTO,
    CONNECTION_HOST_NONE,
    CONNECTION_HOST_USB,
    CONNECTION_HOST_BLUETOOTH,
    CONNECTION_HOST_2P4GHZ,
} connection_host_t;

typedef union {
    uint16_t raw;
    struct {
        bool swap_control_capslock : 1;
        bool capslock_to_control : 1;
        bool swap_lalt_lgui : 1;
        bool swap_ralt_rgui : 1;
        bool no_gui : 1;
        bool swap_grave_esc : 1;
        bool swap_backslash_backspace : 1;
        bool nkro : 1;
    };
} keymap_config_t;

extern keymap_config_t keymap_config;

typedef union {
    uint8_t raw;
    struct {
        bool num_lock : 1;
        bool caps_lock : 1;
        bool scroll_lock : 1;
        bool compose : 1;
        bool kana : 1;
    };
} led_t;

typedef struct {
    bool pressed;
} keyevent_t;

typedef struct {
    keyevent_t event;
} keyrecord_t;

typedef struct {
    uint8_t mods;
    uint8_t reserved;
    uint8_t keys[6];
} report_keyboard_t;

typedef struct {
    uint8_t mods;
    uint8_t bits[30];
} report_nkro_t;

typedef struct {
    uint8_t buttons;
    int16_t x;
    int16_t y;
    int16_t v;
    int16_t h;
} report_mouse_t;

typedef struct {
    uint8_t (*keyboard_leds)(void);
    void (*send_keyboard)(report_keyboard_t *);
    void (*send_nkro)(report_nkro_t *);
    void (*send_mouse)(report_mouse_t *);
    void (*send_extra)(void *);
    void (*send_raw_hid)(uint8_t *, uint8_t);
} host_driver_t;

/* QMK RGB Matrix types */
#define LED_FLAG_MODIFIER  0x01U
#define LED_FLAG_UNDERGLOW 0x02U
#define LED_FLAG_KEYLIGHT  0x04U
#define LED_FLAG_INDICATOR 0x08U

typedef struct {
    uint8_t x;
    uint8_t y;
} led_point_t;

typedef struct {
    uint8_t     matrix_co[MATRIX_ROWS][MATRIX_COLS];
    led_point_t point[71];
    uint8_t     flags[71];
} led_config_t;

typedef struct {
    void (*init)(void);
    void (*set_color)(int index, uint8_t r, uint8_t g, uint8_t b);
    void (*set_color_all)(uint8_t r, uint8_t g, uint8_t b);
    void (*flush)(void);
} rgb_matrix_driver_t;

/* QMK keycode constants */
#define KC_NO              0x0000U
#define KC_TAB             0x002BU
#define KC_E               0x0008U
#define KC_MISSION_CONTROL 0x00C1U
#define KC_LAUNCHPAD       0x00C2U
#define QK_LGUI            0x0800U
#define LGUI(kc)           (QK_LGUI | (kc))
#define RM_TOGG            0x7842U
#define QK_KB_0            0x7E00U

/* ============================================================================
 * Mocked HAL & QMK Function Declarations
 * ============================================================================ */
void osalSysLock(void);
void osalSysUnlock(void);
void osalSysLockFromISR(void);
void osalSysUnlockFromISR(void);

void    palSetLine(ioline_t line);
void    palClearLine(ioline_t line);
void    palSetLineMode(ioline_t line, iomode_t mode);
uint8_t palReadLine(ioline_t line);

void    gpio_set_pin_input(pin_t pin);
void    gpio_set_pin_input_high(pin_t pin);
void    gpio_set_pin_output_push_pull(pin_t pin);
void    gpio_write_pin_high(pin_t pin);
void    gpio_write_pin_low(pin_t pin);
uint8_t gpio_read_pin(pin_t pin);

uint16_t timer_read(void);
uint32_t timer_read32(void);
uint16_t timer_elapsed(uint16_t last);
uint32_t timer_elapsed32(uint32_t last);
void     wait_ms(uint16_t ms);

void   sdStart(SerialDriver *sdp, const SerialConfig *config);
size_t sdWriteTimeout(SerialDriver *sdp, const uint8_t *bp, size_t n, sysinterval_t timeout);
msg_t  sdGetTimeout(SerialDriver *sdp, sysinterval_t timeout);

void pwmStart(PWMDriver *pwmp, const PWMConfig *config);
void pwmStop(PWMDriver *pwmp);
void pwmEnableChannel(PWMDriver *pwmp, uint32_t channel, uint32_t width);
void pwmDisableChannel(PWMDriver *pwmp, uint32_t channel);

void gptStart(GPTDriver *gptp, const GPTConfig *config);
void gptStop(GPTDriver *gptp);
void gptStartContinuous(GPTDriver *gptp, uint32_t interval);
void gptStopTimer(GPTDriver *gptp);

adc_mux pinToMux(pin_t pin);
int16_t analogReadPin(pin_t pin);
int16_t adc_read(adc_mux mux);

connection_host_t connection_get_host(void);
connection_host_t connection_get_host_raw(void);
void              connection_set_host_noeeprom(connection_host_t host);

bool           usb_connected_state(void);
void           usb_disconnect(void);
void           usbWakeupHost(USBDriver *usbp);
host_driver_t *host_get_driver(void);
led_t          host_keyboard_led_state(void);

bool nvm_eeconfig_is_enabled(void);
bool eeconfig_is_enabled(void);
bool via_eeprom_is_valid(void);
void eeconfig_read_keymap(keymap_config_t *cfg);
void eeconfig_update_keymap(const keymap_config_t *cfg);
void clear_keyboard(void);
void reset_keyboard(void);
void register_code16(uint16_t kc);
void unregister_code16(uint16_t kc);

bool rgb_matrix_is_enabled(void);
void rgb_matrix_enable(void);
void rgb_matrix_enable_noeeprom(void);
void rgb_matrix_disable_noeeprom(void);
void rgb_matrix_set_color(int index, uint8_t r, uint8_t g, uint8_t b);
void rgb_matrix_set_color_all(uint8_t r, uint8_t g, uint8_t b);

/* Weak user hooks called by zoom65_v2_wireless.c */
void eeconfig_init_user(void);
void keyboard_pre_init_user(void);
void keyboard_post_init_user(void);
void housekeeping_task_user(void);
void suspend_power_down_user(void);
void suspend_wakeup_init_user(void);
bool shutdown_user(bool jump_to_bootloader);
bool process_record_user(uint16_t keycode, keyrecord_t *record);
bool rgb_matrix_indicators_user(void);

/* ============================================================================
 * Test Control & Inspection APIs
 * ============================================================================ */
#define MOCK_UART_TX_CAP    4096U
#define MOCK_UART_RX_CAP    1024U
#define MOCK_ADC_QUEUE_CAP  256U
#define MOCK_KEY_EVENTS_CAP 128U
#define MOCK_PIN_EVENTS_CAP 512U

typedef struct {
    pin_t    pin;
    uint8_t  level;
    uint32_t time_ms;
} mock_pin_event_t;

typedef struct {
    /* Time */
    uint32_t now_ms;
    uint32_t total_wait_ms;

    /* Lock balance verification */
    int lock_depth;
    int isr_lock_depth;
    int lock_calls;
    int isr_lock_calls;

    /* GPIO state & history */
    uint8_t          pin_level[MOCK_PIN_COUNT];
    iomode_t         pin_mode[MOCK_PIN_COUNT];
    mock_pin_event_t pin_events[MOCK_PIN_EVENTS_CAP];
    size_t           pin_event_count;
    bool             record_pin_events;

    /* SPI1 inspection */
    uint32_t spi_write_count;
    uint16_t spi_last_words[64];
    size_t   spi_last_count;
    uint32_t le_pulse_count;
    uint32_t latch_sck_edges; /* rising edges on PA5 while PA4==1 and PA5 is GPIO PP */

    /* TMR1 NVIC state */
    bool     tmr1_irq_enabled;
    uint32_t tmr1_irq_prio;
    uint32_t tmr1_irq_clear_count;
    uint32_t tmr1_irq_enable_le_count; /* le_pulse_count at the moment nvicEnableVector ran */

    /* PWM / GPT state */
    bool          pwm_running;
    uint32_t      pwm_freq;
    uint32_t      pwm_period;
    uint32_t      pwm_duty;
    bool          gpt_running;
    uint32_t      gpt_freq;
    uint32_t      gpt_interval;
    gptcallback_t gpt_cb;

    /* UART SD2 */
    bool     sd_started;
    uint32_t sd_baud;
    uint8_t  uart_tx[MOCK_UART_TX_CAP];
    size_t   uart_tx_len;
    msg_t    uart_rx[MOCK_UART_RX_CAP];
    size_t   uart_rx_head;
    size_t   uart_rx_tail;

    /* ADC */
    int16_t adc_queue[MOCK_ADC_QUEUE_CAP];
    size_t  adc_queue_head;
    size_t  adc_queue_tail;
    int16_t adc_default;
    uint32_t adc_read_count;
    uint32_t analog_read_pin_count;

    /* USB / Connection / Raw HID */
    connection_host_t conn_desired;
    bool              bt_connected_override;
    bool              use_bt_connected_override;
    uint32_t          usb_wakeup_count;
    uint32_t          usb_disconnect_count;
    uint8_t           raw_hid_last[64];
    uint8_t           raw_hid_last_len;
    uint32_t          raw_hid_send_count;

    /* QMK keyboard & RGB state */
    bool     eeconfig_enabled;
    bool     via_eeprom_valid;
    led_t    host_leds;
    uint32_t eeconfig_keymap_writes;
    uint32_t clear_keyboard_count;
    uint32_t reset_keyboard_count;
    uint16_t key_reg[MOCK_KEY_EVENTS_CAP];
    size_t   key_reg_count;
    uint16_t key_unreg[MOCK_KEY_EVENTS_CAP];
    size_t   key_unreg_count;

    bool     rgb_enabled;
    uint32_t rgb_enable_eeprom_count;
    uint8_t  rgb_leds[71][3];
} mock_state_t;

extern mock_state_t g_mock;

void mock_reset(void);
void mock_advance_ms(uint32_t delta_ms);
void mock_uart_push_rx_str(const char *s);
void mock_uart_push_rx_msg(msg_t m);
void mock_uart_clear_tx(void);
void mock_adc_push(int16_t sample);
void mock_spi_record_write(uint16_t word);
