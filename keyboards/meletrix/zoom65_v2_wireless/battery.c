// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "battery.h"

#ifndef ZOOM65_HOST_TEST
#    include <hal.h>
#    include "analog.h"
#    include "blackbox.h"
#    include "gpio.h"
#    include "timer.h"

#    ifndef ZOOM65_VBUS_PIN
#        define ZOOM65_VBUS_PIN A9
#    endif
#    ifndef ZOOM65_CHRG_PIN
#        define ZOOM65_CHRG_PIN A0
#    endif
#    ifndef ZOOM65_BAT_ADC_PIN
#        define ZOOM65_BAT_ADC_PIN C3
#    endif

/* QMK's platforms/chibios/drivers/analog.c treats AT32F415 as USE_ADCV2 and
 * defaults ADC_RESOLUTION to 10-bit (shifting the 12-bit hardware sample >> 2).
 * Scale analogReadPin() back to 12-bit (0..4095) before battery_adc_to_mv(). */
#    if defined(ADC_RESOLUTION) && (ADC_RESOLUTION == 12)
#        define ZOOM65_ADC_TO_12BIT_SHIFT 0U
#    elif defined(ADC_RESOLUTION) && (ADC_RESOLUTION == 8)
#        define ZOOM65_ADC_TO_12BIT_SHIFT 4U
#    elif defined(ADC_RESOLUTION) && (ADC_RESOLUTION == 6)
#        define ZOOM65_ADC_TO_12BIT_SHIFT 6U
#    else
#        define ZOOM65_ADC_TO_12BIT_SHIFT 2U
#    endif
#endif /* ZOOM65_HOST_TEST */

#define BATTERY_ADC_SAMPLES          10U
#define BATTERY_ADC_STEP_INTERVAL_MS 100U /* 1 sample every 100 ms = 10-sample avg every 1.0 s (zero burst stall) */
#define BATTERY_CHRG_INTERVAL_MS     10U
#define BATTERY_CHRG_DEBOUNCE_CNT    32U

static uint16_t cached_mv         = 0;
static uint8_t  cached_level_10   = 0;
static bool     chrg_debounced    = false;
static uint8_t  chrg_debounce_cnt = 0;

#ifndef ZOOM65_HOST_TEST
static uint32_t adc_timer       = 0;
static uint32_t chrg_timer      = 0;
static uint32_t adc_accum_sum   = 0;
static uint8_t  adc_accum_cnt   = 0;
static uint8_t  adc_valid_cnt   = 0;
#endif

uint16_t battery_adc_to_mv(uint16_t adc_raw) {
    /* Stock firmware @0x08002828: 3300 mV / 4096 == 825 / 1024; 6:1 voltage divider */
    uint32_t mv = (((uint32_t)adc_raw * 825U) >> 10) * 6U;
    if (mv > UINT16_MAX) {
        return UINT16_MAX;
    }
    return (uint16_t)mv;
}

uint8_t battery_mv_to_level_10(uint16_t mv) {
    /* Exact stock firmware 10-step thresholds (mV) */
    static const uint16_t thresholds[10] = {
        4100U, 4000U, 3980U, 3920U, 3860U,
        3820U, 3790U, 3740U, 3680U, 3500U,
    };
    for (uint8_t i = 0; i < 10U; i++) {
        if (mv >= thresholds[i]) {
            return (uint8_t)(10U - i);
        }
    }
    return 0U;
}

uint8_t battery_mv_to_level_4(uint16_t mv) {
    /* Exact stock firmware 4-step thresholds (mV) */
    static const uint16_t thresholds[4] = {
        3830U, 3690U, 3590U, 3500U,
    };
    for (uint8_t i = 0; i < 4U; i++) {
        if (mv >= thresholds[i]) {
            return (uint8_t)(4U - i);
        }
    }
    return 0U;
}

static void battery_update_chrg_debounce(bool raw_charging) {
    if (raw_charging != chrg_debounced) {
        if (++chrg_debounce_cnt >= BATTERY_CHRG_DEBOUNCE_CNT) {
            chrg_debounced    = raw_charging;
            chrg_debounce_cnt = 0;
#ifndef ZOOM65_HOST_TEST
            blackbox_log(BB_EVT_BAT_SAMPLE,
                         (uint8_t)((cached_level_10 & 0x7FU) | (chrg_debounced ? 0x80U : 0U)),
                         cached_mv);
#endif
        }
    } else {
        chrg_debounce_cnt = 0;
    }
}

#ifndef ZOOM65_HOST_TEST
static void battery_publish_accum(uint32_t sum, uint8_t valid_cnt) {
    if (valid_cnt == 0U) {
        /* All ADC reads in this window returned negative error; preserve last valid reading. */
        return;
    }
    uint32_t scaled = ((sum << ZOOM65_ADC_TO_12BIT_SHIFT) + (valid_cnt / 2U)) / valid_cnt;
    if (scaled > 4095U) {
        scaled = 4095U;
    }
    uint8_t prev_lvl = cached_level_10;
    cached_mv        = battery_adc_to_mv((uint16_t)scaled);
    cached_level_10  = battery_mv_to_level_10(cached_mv);
    if (cached_level_10 != prev_lvl) {
        blackbox_log(BB_EVT_BAT_SAMPLE,
                     (uint8_t)((cached_level_10 & 0x7FU) | (chrg_debounced ? 0x80U : 0U)),
                     cached_mv);
    }
}

static void battery_sample_burst_init(void) {
    adc_mux mux = pinToMux(ZOOM65_BAT_ADC_PIN);
    /* Discard 1 dummy conversion so ADC1 stabilizes after power-up on the 6:1 divider */
    (void)adc_read(mux);

    uint32_t sum       = 0;
    uint8_t  valid_cnt = 0;
    for (uint8_t i = 0; i < BATTERY_ADC_SAMPLES; i++) {
        int16_t sample = adc_read(mux);
        if (sample >= 0) {
            sum += (uint32_t)sample;
            valid_cnt++;
        }
    }
    battery_publish_accum(sum, valid_cnt);
}

static void battery_sample_step(void) {
    int16_t sample = adc_read(pinToMux(ZOOM65_BAT_ADC_PIN));
    if (sample >= 0) {
        adc_accum_sum += (uint32_t)sample;
        adc_valid_cnt++;
    }
    if (++adc_accum_cnt >= BATTERY_ADC_SAMPLES) {
        battery_publish_accum(adc_accum_sum, adc_valid_cnt);
        adc_accum_sum = 0U;
        adc_accum_cnt = 0U;
        adc_valid_cnt = 0U;
    }
}
#endif /* ZOOM65_HOST_TEST */

void battery_init(void) {
    cached_mv         = 0;
    cached_level_10   = 0;
    chrg_debounced    = false;
    chrg_debounce_cnt = 0;

#ifndef ZOOM65_HOST_TEST
    adc_accum_sum = 0;
    adc_accum_cnt = 0;
    adc_valid_cnt = 0;

    /* Configure PA9 (VBUS), PA0 (CHRG#), and PC3 (ADC1_IN13) under system lock to avoid
     * GPIOA/GPIOC CFGLR/CFGHR RMW races with any active ISR. */
    osalSysLock();
    gpio_set_pin_input(ZOOM65_VBUS_PIN);
    gpio_set_pin_input_high(ZOOM65_CHRG_PIN);
    palSetLineMode(ZOOM65_BAT_ADC_PIN, PAL_MODE_INPUT_ANALOG);
    osalSysUnlock();

    /* Initial CHRG# state and initial 10-sample ADC reading at boot */
    chrg_debounced = (gpio_read_pin(ZOOM65_CHRG_PIN) == 0);
    battery_sample_burst_init();

    uint32_t now = timer_read32();
    adc_timer    = now;
    chrg_timer   = now;
#endif
}

void battery_task(void) {
#ifndef ZOOM65_HOST_TEST
    if (timer_elapsed32(chrg_timer) >= BATTERY_CHRG_INTERVAL_MS) {
        chrg_timer        = timer_read32();
        bool raw_charging = (gpio_read_pin(ZOOM65_CHRG_PIN) == 0);
        battery_update_chrg_debounce(raw_charging);
    }

    if (timer_elapsed32(adc_timer) >= BATTERY_ADC_STEP_INTERVAL_MS) {
        adc_timer = timer_read32();
        battery_sample_step();
    }
#else
    (void)battery_update_chrg_debounce;
#endif
}

uint16_t battery_get_mv(void) {
    return cached_mv;
}

uint8_t battery_get_level_10(void) {
    return cached_level_10;
}

bool battery_is_charging(void) {
    return chrg_debounced;
}

bool battery_is_usb_present(void) {
#ifndef ZOOM65_HOST_TEST
    return gpio_read_pin(ZOOM65_VBUS_PIN) != 0;
#else
    return false;
#endif
}
