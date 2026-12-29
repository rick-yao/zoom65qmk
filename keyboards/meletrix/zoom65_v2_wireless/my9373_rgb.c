// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "my9373_rgb.h"

#include <hal.h>
#include "config.h"
#include "gpio.h"
#include "util.h"
#include "wait.h"

#ifdef RGB_MATRIX_ENABLE

STATIC_ASSERT(RGB_MATRIX_LED_COUNT == MY9373_LED_COUNT,
              "RGB_MATRIX_LED_COUNT in config.h must match MY9373_LED_COUNT (71)");

/* 2 MHz GCLK on PA8 (TMR1_CH1) from AT32_TMRCLK2 (144 MHz -> period = 72 ticks, 50% duty = 36).
 * Hardware repetition counter RPR = 127 + One-Pulse Mode (OCMEN) emits EXACTLY 128 GCLK pulses
 * per row and stops cleanly at LOW (PWM Mode 2) in silicon — zero IRQ jitter, zero row drift! */
#define MY9373_GCLK_FREQ_HZ       2000000U
#define MY9373_GCLK_PERIOD        (AT32_TMRCLK2 / MY9373_GCLK_FREQ_HZ)
#define MY9373_GCLK_DUTY_50       (MY9373_GCLK_PERIOD / 2U)
#define MY9373_GCLKS_PER_ROW      128U
#define MY9373_TMR1_IRQ_PRIORITY  6U

static const ioline_t k_row_pins[MY9373_ROWS] = {
    ZOOM65_RGB_ROW0_PIN,
    ZOOM65_RGB_ROW1_PIN,
    ZOOM65_RGB_ROW2_PIN,
    ZOOM65_RGB_ROW3_PIN,
    ZOOM65_RGB_ROW4_PIN,
};

static my9373_framebuffer_t s_fb;
static uint8_t              s_rgb_cache[MY9373_LED_COUNT][3];
static bool                 s_battery_mode = false;
static bool                 s_fb_dirty     = false;
static bool                 s_initialized  = false;
static bool                 s_powered      = false;

/* Fast single-pin AT32F415 GPIOA mode switches (50 MHz PP = 0x3, 50 MHz AF PP = 0xB).
 * Only touches the specific register (CFGHR for PA8, CFGLR for PA5) rather than both,
 * avoiding ChibiOS _pal_lld_setgroupmode() overhead and cross-register RMW hazards. */
#define AT32_GPIO_MODE_OUT_PP_50M 0x3U
#define AT32_GPIO_MODE_AF_PP_50M  0xBU

static inline void my9373_pa8_set_mode_isr(uint32_t mode4) {
    osalSysLockFromISR();
    GPIOA->CFGHR = (GPIOA->CFGHR & ~(0xFU << 0U)) | (mode4 << 0U);
    osalSysUnlockFromISR();
}

static inline void my9373_pa5_set_mode_isr(uint32_t mode4) {
    osalSysLockFromISR();
    GPIOA->CFGLR = (GPIOA->CFGLR & ~(0xFU << 20U)) | (mode4 << 20U);
    osalSysUnlockFromISR();
}

static inline void my9373_pa5_set_mode_thread(uint32_t mode4) {
    osalSysLock();
    GPIOA->CFGLR = (GPIOA->CFGLR & ~(0xFU << 20U)) | (mode4 << 20U);
    osalSysUnlock();
}

/* Shared with TMR1 OVF exact-128-GCLK scan ISR:
 * - While s_frame_pending == false, ISR only switches rows & blanks PA8 (never touches PA4/PA5/SPI1).
 * - Main thread only runs SPI1 in flush() when s_frame_pending == false, then sets s_frame_pending = true.
 * - Next ISR executes the 5-clock global latch on PA4/PA5, resets row to 0, and clears s_frame_pending. */
static volatile bool    s_frame_pending = false;
static volatile uint8_t s_active_row    = 0U;

static inline void my9373_short_delay(uint32_t loops) {
    for (volatile uint32_t i = 0U; i < loops; ++i) {
        __NOP();
    }
}

static inline void my9373_all_rows_off(void) {
    palClearLine(ZOOM65_RGB_ROW0_PIN);
    palClearLine(ZOOM65_RGB_ROW1_PIN);
    palClearLine(ZOOM65_RGB_ROW2_PIN);
    palClearLine(ZOOM65_RGB_ROW3_PIN);
    palClearLine(ZOOM65_RGB_ROW4_PIN);
}

static inline void my9373_spi_write16(uint16_t word) {
    while ((SPI1->STS & SPI_STS_TDBE) == 0U) {
    }
    SPI1->DT = word;
}

static inline void my9373_spi_wait_idle(void) {
    while ((SPI1->STS & SPI_STS_TDBE) == 0U) {
    }
    while ((SPI1->STS & SPI_STS_BF) != 0U) {
    }
    (void)SPI1->DT;
}

/* Global display switch command (@0x0800c77c):
 * Hold PA4 (LE) HIGH and manually clock 5 rising edges on PA5 (SCK), then restore PA5 to SPI1_SCK AF
 * and pull PA4 LOW. Called from TMR1 OVF ISR (in_isr=true) or synchronously during POR init (in_isr=false). */
static void my9373_global_latch(bool in_isr) {
    palSetLine(ZOOM65_RGB_LE_PIN);
    palClearLine(ZOOM65_RGB_SCK_PIN);
    if (in_isr) {
        my9373_pa5_set_mode_isr(AT32_GPIO_MODE_OUT_PP_50M);
    } else {
        my9373_pa5_set_mode_thread(AT32_GPIO_MODE_OUT_PP_50M);
    }
    my9373_short_delay(4U);

    for (uint8_t clk = 0U; clk < 5U; ++clk) {
        palSetLine(ZOOM65_RGB_SCK_PIN);
        my9373_short_delay(4U);
        palClearLine(ZOOM65_RGB_SCK_PIN);
        my9373_short_delay(4U);
    }

    if (in_isr) {
        my9373_pa5_set_mode_isr(AT32_GPIO_MODE_AF_PP_50M);
    } else {
        my9373_pa5_set_mode_thread(AT32_GPIO_MODE_AF_PP_50M);
    }
    palClearLine(ZOOM65_RGB_LE_PIN);
}

/* TMR1 Overflow (IRQ 25) exact-128-GCLK row multiplexing & blanking ISR.
 * Hardware OCMEN has already frozen PA8 cleanly at LOW after the exact 128th GCLK pulse.
 * Uses locked single-register bitfield writes for PA8/PA5 and latches cleanly at the
 * Row 4 -> Row 0 boundary so every MY9373 internal row stays 100% locked to its physical row PMOS. */
void my9373_scan_isr(void) {
    /* Clear TMR1 overflow flag */
    AT32_TMR1->ISTS = ~AT32_TMR_ISTS_OVFIF;

    /* 1. Turn off ONLY the currently active high-side row PMOS switch (dead-time start) */
    palClearLine(k_row_pins[s_active_row]);

    /* 2. Stock blanking / row-advance pulse on PA8 (@0x08003d1a..0x08003d3e) */
    palClearLine(ZOOM65_RGB_GCLK_PIN);
    my9373_pa8_set_mode_isr(AT32_GPIO_MODE_OUT_PP_50M);
    my9373_short_delay(3U);
    palSetLine(ZOOM65_RGB_GCLK_PIN);
    my9373_short_delay(3U);
    palClearLine(ZOOM65_RGB_GCLK_PIN);
    my9373_short_delay(12U); /* ~1 us dead-time before switching high-side row PMOS */

    /* 3. Advance row; latch a newly shifted SPI frame only at the Row 4 -> Row 0 frame boundary */
    uint8_t next_row = (uint8_t)(s_active_row + 1U);
    if (next_row >= MY9373_ROWS) {
        if (s_frame_pending) {
            my9373_global_latch(true);
            s_frame_pending = false;
        }
        next_row = 0U;
    }
    s_active_row = next_row;

    /* 4. Enable active row PMOS, restore PA8 to TMR1_CH1 AF, and fire next exact 128-GCLK burst */
    palSetLine(k_row_pins[s_active_row]);
    my9373_pa8_set_mode_isr(AT32_GPIO_MODE_AF_PP_50M);
    AT32_TMR1->CTRL1 |= AT32_TMR_CTRL1_TMREN;
}

OSAL_IRQ_HANDLER(AT32_TMR1_OVF_TMR10_HANDLER) {
    OSAL_IRQ_PROLOGUE();
    my9373_scan_isr();
    OSAL_IRQ_EPILOGUE();
}

static void my9373_tmr1_init_burst(void) {
    /* Enable and reset TMR1 on APB2 (144 MHz TMRCLK2) */
    CRM->APB2EN |= CRM_APB2EN_TMR1EN;
    CRM->APB2RST |= CRM_APB2RST_TMR1RST;
    CRM->APB2RST &= ~CRM_APB2RST_TMR1RST;

    /* Configure exact 128-cycle 2 MHz GCLK one-pulse burst in PWM Mode 2 (OC1M=7):
     * CVAL < 36 -> PA8 LOW, CVAL >= 36 -> PA8 HIGH; on 128th wrap CVAL=0 -> PA8 stops LOW! */
    AT32_TMR1->CTRL1  = 0U;
    AT32_TMR1->DIV    = 0U;
    AT32_TMR1->PR     = (uint32_t)(MY9373_GCLK_PERIOD - 1U);
    AT32_TMR1->CDT[0] = (uint32_t)MY9373_GCLK_DUTY_50;
    AT32_TMR1->RPR    = (uint32_t)(MY9373_GCLKS_PER_ROW - 1U);
    AT32_TMR1->CM1    = AT32_TMR_CM1_C1OCTRL(7U) | AT32_TMR_CM1_C1OBEN;
    AT32_TMR1->CCTRL  = AT32_TMR_CCTRL_C1EN;
    AT32_TMR1->BRK    = AT32_TMR_BRK_OEN;
    AT32_TMR1->SWEVT  = AT32_TMR_SWEVT_OVFSWTR; /* preload PR, CDT[0], and RPR=127 */
    AT32_TMR1->ISTS   = 0U;
    AT32_TMR1->IDEN   = AT32_TMR_IDEN_OVFIEN;
    AT32_TMR1->CTRL1  = AT32_TMR_CTRL1_PRBEN | AT32_TMR_CTRL1_OCMEN;
    /* Note: NVIC IRQ 25 is cleared and enabled AFTER the synchronous POR zero-frame
     * latch in my9373_power_on_sequence() so no stale pending IRQ can ever fire mid-POR. */
}

static void my9373_spi1_init(void) {
    /* Enable and reset SPI1 on APB2 (72 MHz) */
    CRM->APB2EN |= CRM_APB2EN_SPI1EN;
    CRM->APB2RST |= CRM_APB2RST_SPI1RST;
    CRM->APB2RST &= ~CRM_APB2RST_SPI1RST;

    /* 16-bit Master TX, CPOL=0, CPHA=0, MSB-first, software CS high, DIV4 (18 MHz SCK,
     * matching stock firmware @0x0800c686 for 2x faster RGB frame shifts). */
    SPI1->CTRL2 = 0U;
    SPI1->CTRL1 = SPI_CTRL1_MSTEN | SPI_CTRL1_MDIV_0 | SPI_CTRL1_SWCSEN |
                  SPI_CTRL1_SWCSIL | SPI_CTRL1_FBN;
    SPI1->CTRL1 |= SPI_CTRL1_SPIEN;
}

/* Zero-copy, zero-stack-buffer SPI1 frame streamer (fb == NULL streams all-zero POR frame) */
static void my9373_shift_frame_spi(const my9373_framebuffer_t *fb) {
    /* 1. Send 3x MY9373 configuration burst: {0x003A, 0x923F} x 3 (0 bytes stack) */
    palClearLine(ZOOM65_RGB_LE_PIN);
    for (uint8_t chip = 0U; chip < MY9373_CHIPS_PER_ROW; ++chip) {
        my9373_spi_write16(MY9373_CFG_WORD0);
        my9373_spi_write16(MY9373_CFG_WORD1);
    }
    my9373_spi_wait_idle();
    palSetLine(ZOOM65_RGB_LE_PIN);
    my9373_short_delay(2U);
    palClearLine(ZOOM65_RGB_LE_PIN);

    /* 2. Stream all 5 rows directly backwards (Chip 2 -> Chip 1 -> Chip 0, 0 bytes stack) */
    for (uint8_t row = 0U; row < MY9373_ROWS; ++row) {
        palClearLine(ZOOM65_RGB_LE_PIN);
        if (fb == NULL) {
            for (uint8_t i = 0U; i < MY9373_WORDS_PER_ROW; ++i) {
                my9373_spi_write16(0U);
            }
        } else {
            const uint16_t *line = fb->words[row];
            for (int i = 47; i >= 32; --i) {
                my9373_spi_write16(line[i]);
            }
            for (int i = 31; i >= 16; --i) {
                my9373_spi_write16(line[i]);
            }
            for (int i = 15; i >= 0; --i) {
                my9373_spi_write16(line[i]);
            }
        }
        my9373_spi_wait_idle();
        palSetLine(ZOOM65_RGB_LE_PIN);
        my9373_short_delay(2U);
        palClearLine(ZOOM65_RGB_LE_PIN);
    }
}

void my9373_early_gpio_safe(void) {
    /* Override GENERIC_AT32_F415XX default INPUT_PULLUP on active-HIGH RGB power & row PMOS gates */
    osalSysLock();
    palClearLine(ZOOM65_RGB_POWER_PIN);
    palSetLineMode(ZOOM65_RGB_POWER_PIN, PAL_MODE_OUTPUT_PUSHPULL);
    for (uint8_t r = 0U; r < MY9373_ROWS; ++r) {
        palClearLine(k_row_pins[r]);
        palSetLineMode(k_row_pins[r], PAL_MODE_OUTPUT_PUSHPULL);
    }
    osalSysUnlock();
}

static void my9373_power_on_sequence(void) {
    /* Keep all 5 row PMOS switches OFF throughout power-on reset */
    osalSysLock();
    for (uint8_t r = 0U; r < MY9373_ROWS; ++r) {
        palClearLine(k_row_pins[r]);
        palSetLineMode(k_row_pins[r], PAL_MODE_OUTPUT_PUSHPULL);
    }

    /* Configure SPI1 pins: PA4 (LE) GPIO LOW, PA5 (SCK) & PA7 (MOSI) AF push-pull, PA8 (GCLK) AF */
    palClearLine(ZOOM65_RGB_LE_PIN);
    palSetLineMode(ZOOM65_RGB_LE_PIN, PAL_MODE_OUTPUT_PUSHPULL);
    palSetLineMode(ZOOM65_RGB_SCK_PIN, PAL_MODE_AT32_MUX_PUSHPULL);
    palSetLineMode(ZOOM65_RGB_MOSI_PIN, PAL_MODE_AT32_MUX_PUSHPULL);
    palSetLineMode(ZOOM65_RGB_GCLK_PIN, PAL_MODE_AT32_MUX_PUSHPULL);

    /* Power on the RGB rail via PB2 (active HIGH) */
    palSetLine(ZOOM65_RGB_POWER_PIN);
    palSetLineMode(ZOOM65_RGB_POWER_PIN, PAL_MODE_OUTPUT_PUSHPULL);
    osalSysUnlock();

    /* Allow MY9373 internal power-on reset to settle before SPI configuration */
    wait_ms(2);

    /* Initialize SPI1 and configure TMR1 exact-128-GCLK one-pulse hardware engine */
    my9373_spi1_init();
    my9373_tmr1_init_burst();

    /* Synchronously clock pre-config latch (@0x0800b4de) + {0x003A, 0x923F} x 3 +
     * all-zero grayscale frame + 5-clock global display switch latch (locks MY9373 to Row 0). */
    my9373_global_latch(false);
    my9373_shift_frame_spi(NULL);
    my9373_global_latch(false);

    /* Phase-lock Row 0 PMOS with MY9373 Row 0, clear any stale NVIC pending bit,
     * enable TMR1 OVF IRQ 25, and launch the first exact 128-GCLK burst atomically. */
    osalSysLock();
    my9373_all_rows_off();
    s_active_row    = 0U;
    s_frame_pending = false;
    palSetLine(k_row_pins[0U]);
    AT32_TMR1->ISTS = 0U;
    nvicClearPending(AT32_TMR1_OVF_TMR10_NUMBER);
    nvicEnableVector(AT32_TMR1_OVF_TMR10_NUMBER, MY9373_TMR1_IRQ_PRIORITY);
    AT32_TMR1->CTRL1 |= AT32_TMR_CTRL1_TMREN;
    osalSysUnlock();

    s_powered  = true;
    s_fb_dirty = true;
}

void my9373_set_power(bool on) {
    if (!s_initialized) {
        if (!on) {
            my9373_early_gpio_safe();
        }
        return;
    }
    if (s_powered == on) {
        return;
    }

    if (on) {
        my9373_power_on_sequence();
    } else {
        /* Stop TMR1 burst engine & disable/clear NVIC IRQ first so ISR can never re-enable any row PMOS */
        nvicDisableVector(AT32_TMR1_OVF_TMR10_NUMBER);
        AT32_TMR1->IDEN  = 0U;
        AT32_TMR1->CTRL1 = 0U;
        AT32_TMR1->BRK   = 0U;
        AT32_TMR1->ISTS  = 0U;
        nvicClearPending(AT32_TMR1_OVF_TMR10_NUMBER);
#if defined(__arm__)
        __DSB();
        __ISB();
#endif
        SPI1->CTRL1 &= ~SPI_CTRL1_SPIEN;

        osalSysLock();
        s_frame_pending = false;
        my9373_all_rows_off();

        /* Drive SPI1/GCLK lines LOW so they do not back-feed unpowered MY9373 ICs */
        palClearLine(ZOOM65_RGB_LE_PIN);
        palClearLine(ZOOM65_RGB_SCK_PIN);
        palClearLine(ZOOM65_RGB_MOSI_PIN);
        palClearLine(ZOOM65_RGB_GCLK_PIN);
        palSetLineMode(ZOOM65_RGB_SCK_PIN, PAL_MODE_OUTPUT_PUSHPULL);
        palSetLineMode(ZOOM65_RGB_MOSI_PIN, PAL_MODE_OUTPUT_PUSHPULL);
        palSetLineMode(ZOOM65_RGB_GCLK_PIN, PAL_MODE_OUTPUT_PUSHPULL);

        /* Cut power rail on PB2 (active HIGH) */
        palClearLine(ZOOM65_RGB_POWER_PIN);
        osalSysUnlock();

        s_powered = false;
    }
}

static void my9373_init(void) {
    my9373_fb_clear(&s_fb);
    for (uint8_t i = 0U; i < MY9373_LED_COUNT; ++i) {
        s_rgb_cache[i][0] = 0U;
        s_rgb_cache[i][1] = 0U;
        s_rgb_cache[i][2] = 0U;
    }

    /* Detect USB VBUS before the very first frame so battery boots never spike 3x current */
    osalSysLock();
    gpio_set_pin_input(ZOOM65_VBUS_PIN);
    osalSysUnlock();
    s_battery_mode = (gpio_read_pin(ZOOM65_VBUS_PIN) == 0);

    my9373_power_on_sequence();
    s_initialized = true;
}

static void my9373_set_color(int index, uint8_t r, uint8_t g, uint8_t b) {
    if (index < 0 || index >= MY9373_LED_COUNT) {
        return;
    }

    uint8_t idx = (uint8_t)index;
    if (s_rgb_cache[idx][0] == r && s_rgb_cache[idx][1] == g && s_rgb_cache[idx][2] == b) {
        return;
    }

    s_rgb_cache[idx][0] = r;
    s_rgb_cache[idx][1] = g;
    s_rgb_cache[idx][2] = b;

    my9373_fb_set_led(&s_fb, idx, r, g, b, s_battery_mode);
    s_fb_dirty = true;
}

static void my9373_set_color_all(uint8_t r, uint8_t g, uint8_t b) {
    for (int i = 0; i < MY9373_LED_COUNT; ++i) {
        my9373_set_color(i, r, g, b);
    }
}

static void my9373_flush(void) {
    if (!s_initialized || !s_powered || !s_fb_dirty) {
        return;
    }

    /* Wait until any previous frame's 5-clock global latch completes in TMR1 OVF ISR
     * so main thread and ISR never contend on PA4/PA5/SPI1. Non-blocking retry on next tick. */
    if (s_frame_pending) {
        return;
    }

    my9373_shift_frame_spi(&s_fb);

    /* Hand off to TMR1 OVF ISR for the 5-clock global display switch latch at Row 4 -> Row 0 */
    s_fb_dirty = false;
    osalSysLock();
    s_frame_pending = true;
    osalSysUnlock();
}

void my9373_set_battery_mode(bool on_battery) {
    if (s_battery_mode == on_battery) {
        return;
    }

    s_battery_mode = on_battery;
    my9373_fb_clear(&s_fb);
    for (uint8_t i = 0U; i < MY9373_LED_COUNT; ++i) {
        my9373_fb_set_led(&s_fb, i,
                          s_rgb_cache[i][0], s_rgb_cache[i][1], s_rgb_cache[i][2],
                          s_battery_mode);
    }
    s_fb_dirty = true;
}

const rgb_matrix_driver_t rgb_matrix_driver = {
    .init          = my9373_init,
    .set_color     = my9373_set_color,
    .set_color_all = my9373_set_color_all,
    .flush         = my9373_flush,
};

/* QMK RGB Matrix physical layout & switch-to-LED mapping (5x15 matrix, 71 LEDs).
 * Matches keyboard.json LAYOUT_all and stock LED table @0x08016350 / @0x08016424:
 *   - LED 1..10  = number row '1'..'0' (battery gauge)
 *   - LED 31     = Caps Lock (R2C0)
 *   - LED 46     = ISO Left-Shift extra key (R3C1, unpopulated on ANSI)
 *   - LED 47..49 = Z, X, C (BT1/BT2/BT3 pairing & active-channel indicators)
 *   - Switch [2, 12] = rotary encoder click (NO_LED) */
led_config_t g_led_config = {
    {
        /* Row 0: Esc, 1..0, -, =, Bksp-L, Bksp-R */
        {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14},
        /* Row 1: Tab, Q..], \, Del (LED 30 = {1,15} extra ISO/encoder slot) */
        {15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29},
        /* Row 2: Caps, A..', [2,12]=Knob(NO_LED), Enter, PgUp */
        {31, 32, 33, 34, 35, 36, 37, 38, 39, 40, 41, 42, NO_LED, 43, 44},
        /* Row 3: LShift(45), ISO(46), Z(47), X(48), C(49)../(56), RShift(57), Up(58), PgDn(59) */
        {45, 46, 47, 48, 49, 50, 51, 52, 53, 54, 55, 56, 57, 58, 59},
        /* Row 4: LCtrl, LWin, LAlt, Space-L, --, --, Space-M, Space-R, --, --, RAlt, Fn, Left, Down, Right */
        {60, 61, 62, 63, NO_LED, NO_LED, 64, 65, NO_LED, NO_LED, 66, 67, 68, 69, 70},
    },
    {
        /* Row 0 (indices 0..14) */
        {0, 0},   {15, 0},  {30, 0},  {45, 0},  {60, 0},  {75, 0},  {90, 0},  {105, 0},
        {119, 0}, {134, 0}, {149, 0}, {164, 0}, {179, 0}, {194, 0}, {209, 0},

        /* Row 1 (indices 15..30) */
        {4, 16},   {22, 16},  {37, 16},  {52, 16},  {67, 16},  {82, 16},  {97, 16},  {112, 16},
        {127, 16}, {142, 16}, {157, 16}, {172, 16}, {187, 16}, {205, 16}, {212, 16}, {224, 16},

        /* Row 2 (indices 31..44) */
        {6, 32},   {26, 32},  {41, 32},  {56, 32},  {71, 32},  {86, 32},  {101, 32}, {116, 32},
        {131, 32}, {146, 32}, {161, 32}, {175, 32}, {200, 32}, {224, 32},

        /* Row 3 (indices 45..59) */
        {9, 48},   {34, 48},  {49, 48},  {63, 48},  {78, 48},  {93, 48},  {108, 48}, {123, 48},
        {138, 48}, {153, 48}, {168, 48}, {189, 48}, {198, 48}, {209, 48}, {224, 48},

        /* Row 4 (indices 60..70) */
        {2, 64},   {21, 64},  {39, 64},  {65, 64},  {91, 64},  {121, 64},
        {151, 64}, {170, 64}, {194, 64}, {209, 64}, {224, 64},
    },
    {
        /* Row 0 (indices 0..14) */
        LED_FLAG_MODIFIER, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT,
        LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT,
        LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_MODIFIER, LED_FLAG_MODIFIER,

        /* Row 1 (indices 15..30) */
        LED_FLAG_MODIFIER, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT,
        LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT,
        LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_MODIFIER,
        LED_FLAG_MODIFIER,

        /* Row 2 (indices 31..44) */
        LED_FLAG_MODIFIER | LED_FLAG_INDICATOR,
        LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT,
        LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT,
        LED_FLAG_KEYLIGHT, LED_FLAG_MODIFIER, LED_FLAG_MODIFIER,

        /* Row 3 (indices 45..59) */
        LED_FLAG_MODIFIER,
        LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT,
        LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT,
        LED_FLAG_MODIFIER, LED_FLAG_MODIFIER, LED_FLAG_MODIFIER, LED_FLAG_MODIFIER,

        /* Row 4 (indices 60..70) */
        LED_FLAG_MODIFIER, LED_FLAG_MODIFIER, LED_FLAG_MODIFIER,
        LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT, LED_FLAG_KEYLIGHT,
        LED_FLAG_MODIFIER, LED_FLAG_MODIFIER, LED_FLAG_MODIFIER, LED_FLAG_MODIFIER, LED_FLAG_MODIFIER,
    },
};

#else /* !RGB_MATRIX_ENABLE */

void my9373_early_gpio_safe(void) {}

void my9373_set_power(bool on) {
    (void)on;
}

void my9373_set_battery_mode(bool on_battery) {
    (void)on_battery;
}

#endif /* RGB_MATRIX_ENABLE */
