// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "battery.h"
#include "mock_env.h"

#include <assert.h>
#include <stdio.h>

/* Compile-time sanity check that config.h was included with 12-bit ADC resolution */
_Static_assert(ADC_RESOLUTION == 12, "test_battery_runtime expects config.h ADC_RESOLUTION == 12");

static void push_adc_n(int16_t sample, size_t count) {
    for (size_t i = 0; i < count; i++) {
        mock_adc_push(sample);
    }
}

/* 1. battery_init(): locked GPIO setup (PA9 input, PA0 pull-up, PC3 analog), zero analogReadPin() */
static void test_init_locked_gpio_and_modes(void) {
    mock_reset();
    g_mock.adc_default = 869;

    battery_init();

    assert(g_mock.lock_depth == 0);
    assert(g_mock.lock_calls >= 1);
    assert(g_mock.pin_mode[A9] == PAL_MODE_INPUT);
    assert(g_mock.pin_mode[A0] == PAL_MODE_INPUT_PULLUP);
    assert(g_mock.pin_mode[C3] == PAL_MODE_INPUT_ANALOG);
    assert(g_mock.analog_read_pin_count == 0U);
    assert(g_mock.adc_read_count == 11U); /* 1 dummy + 10 real samples */
}

/* 2. battery_init(): initial CHRG# active-LOW polarity */
static void test_init_initial_chrg_polarity(void) {
    mock_reset();
    g_mock.adc_default   = 869;
    g_mock.pin_level[A0] = 1U; /* HIGH = not charging */
    battery_init();
    assert(!battery_is_charging());

    mock_reset();
    g_mock.adc_default   = 869;
    g_mock.pin_level[A0] = 0U; /* LOW = charging (active LOW) */
    battery_init();
    assert(battery_is_charging());
}

/* 3. battery_init(): 1st dummy ADC sample explicitly discarded */
static void test_init_dummy_adc_sample_discarded(void) {
    mock_reset();
    /* Push 4095 as 1st (dummy) sample, then 10x 869 -> must average to 869 -> 4200 mV, NOT 1191! */
    mock_adc_push(4095);
    push_adc_n(869, 10);

    battery_init();

    assert(g_mock.adc_read_count == 11U);
    assert(g_mock.analog_read_pin_count == 0U);
    assert(battery_get_mv() == 4200U);
    assert(battery_get_level_10() == 10U);
}

/* 4. Spread-spectrum non-stalling ADC sampling: 1 adc_read() every 100ms, publishes on 10th at 1000ms */
static void test_spread_spectrum_adc_sampling(void) {
    mock_reset();
    g_mock.adc_default = 869; /* 4200 mV, level 10 */
    battery_init();
    assert(battery_get_mv() == 4200U);
    assert(battery_get_level_10() == 10U);
    assert(g_mock.adc_read_count == 11U);

    /* Queue 10 samples of 745 -> ((745 * 825) >> 10) * 6 = 600 * 6 = 3600 mV (level 1) */
    push_adc_n(745, 10);

    /* At t=99 ms, no new ADC read yet */
    mock_advance_ms(99);
    battery_task();
    assert(g_mock.adc_read_count == 11U);
    assert(battery_get_mv() == 4200U);

    /* Samples 1..9 at t=100, 200, ..., 900 ms: exactly 1 adc_read() per 100 ms, cached_mv unchanged */
    mock_advance_ms(1);
    battery_task();
    assert(g_mock.adc_read_count == 12U);
    assert(g_mock.analog_read_pin_count == 0U);
    assert(battery_get_mv() == 4200U);

    for (uint32_t step = 2; step <= 9; step++) {
        mock_advance_ms(100);
        battery_task();
        assert(g_mock.adc_read_count == 11U + step);
        assert(g_mock.analog_read_pin_count == 0U);
        assert(battery_get_mv() == 4200U);
        assert(battery_get_level_10() == 10U);
    }

    /* 10th sample at t=1000 ms publishes the new 10-sample average */
    mock_advance_ms(100);
    battery_task();
    assert(g_mock.adc_read_count == 21U);
    assert(g_mock.analog_read_pin_count == 0U);
    assert(battery_get_mv() == 3600U);
    assert(battery_get_level_10() == 1U);
}

/* 5. Subsequent 10-sample cycle resets accumulator cleanly and rounds half-up */
static void test_adc_accumulator_reset_and_rounding(void) {
    mock_reset();
    g_mock.adc_default = 745;
    battery_init();
    assert(battery_get_mv() == 3600U);

    /* 5x 869 + 5x 870 = 8695 -> (8695 + 5) / 10 = 870 -> battery_adc_to_mv(870) = 4200 mV */
    push_adc_n(869, 5);
    push_adc_n(870, 5);
    for (int i = 0; i < 10; i++) {
        mock_advance_ms(100);
        battery_task();
    }
    assert(battery_get_mv() == battery_adc_to_mv(870U));

    /* Next cycle: 6x 800 + 4x 801 = 8004 -> (8004 + 5) / 10 = 800 (no leftover from previous cycle) */
    push_adc_n(800, 6);
    push_adc_n(801, 4);
    for (int i = 0; i < 10; i++) {
        mock_advance_ms(100);
        battery_task();
    }
    assert(battery_get_mv() == battery_adc_to_mv(800U));
    assert(battery_get_level_10() == battery_mv_to_level_10(battery_adc_to_mv(800U)));
    assert(g_mock.analog_read_pin_count == 0U);
}

/* 6. 32-sample CHRG# debounce: false -> true requires exactly 32 samples (320 ms) */
static void test_chrg_debounce_false_to_true(void) {
    mock_reset();
    g_mock.adc_default   = 869;
    g_mock.pin_level[A0] = 1U; /* not charging */
    battery_init();
    assert(!battery_is_charging());

    /* Pull CHRG# LOW (charging) */
    g_mock.pin_level[A0] = 0U;

    /* At 9 ms, not yet sampled */
    mock_advance_ms(9);
    battery_task();
    assert(!battery_is_charging());

    /* 1st sample at 10 ms */
    mock_advance_ms(1);
    battery_task();
    assert(!battery_is_charging());

    /* Samples 2..31 (310 ms total): still false */
    for (int i = 2; i <= 31; i++) {
        mock_advance_ms(10);
        battery_task();
        assert(!battery_is_charging());
    }

    /* 32nd consecutive matching sample (320 ms): flips to true */
    mock_advance_ms(10);
    battery_task();
    assert(battery_is_charging());
}

/* 7. 32-sample CHRG# debounce: true -> false requires exactly 32 samples (320 ms) */
static void test_chrg_debounce_true_to_false(void) {
    mock_reset();
    g_mock.adc_default   = 869;
    g_mock.pin_level[A0] = 0U; /* charging */
    battery_init();
    assert(battery_is_charging());

    /* Release CHRG# HIGH (not charging) */
    g_mock.pin_level[A0] = 1U;

    for (int i = 1; i <= 31; i++) {
        mock_advance_ms(10);
        battery_task();
        assert(battery_is_charging());
    }

    mock_advance_ms(10);
    battery_task();
    assert(!battery_is_charging());
}

/* 8. CHRG# glitch at sample 20 resets debounce counter (both directions) */
static void test_chrg_debounce_glitch_resets_counter(void) {
    mock_reset();
    g_mock.adc_default   = 869;
    g_mock.pin_level[A0] = 1U; /* not charging */
    battery_init();
    assert(!battery_is_charging());

    /* 19 samples of LOW */
    g_mock.pin_level[A0] = 0U;
    for (int i = 0; i < 19; i++) {
        mock_advance_ms(10);
        battery_task();
        assert(!battery_is_charging());
    }

    /* Glitch HIGH on sample 20 -> resets debounce counter to 0 */
    g_mock.pin_level[A0] = 1U;
    mock_advance_ms(10);
    battery_task();
    assert(!battery_is_charging());

    /* Now need a FULL 32 consecutive LOW samples again; 31 must NOT flip */
    g_mock.pin_level[A0] = 0U;
    for (int i = 1; i <= 31; i++) {
        mock_advance_ms(10);
        battery_task();
        assert(!battery_is_charging());
    }
    mock_advance_ms(10);
    battery_task();
    assert(battery_is_charging());

    /* Same glitch reset test for true -> false */
    g_mock.pin_level[A0] = 1U;
    for (int i = 0; i < 19; i++) {
        mock_advance_ms(10);
        battery_task();
        assert(battery_is_charging());
    }
    g_mock.pin_level[A0] = 0U; /* glitch LOW on sample 20 */
    mock_advance_ms(10);
    battery_task();
    assert(battery_is_charging());

    g_mock.pin_level[A0] = 1U;
    for (int i = 1; i <= 31; i++) {
        mock_advance_ms(10);
        battery_task();
        assert(battery_is_charging());
    }
    mock_advance_ms(10);
    battery_task();
    assert(!battery_is_charging());
}

/* 9. Negative ADC sample handling: invalid negative samples discarded without skewing denominator */
static void test_negative_adc_sample_clamping(void) {
    /* Init burst: all negative samples leave cached_mv at 0 */
    mock_reset();
    mock_adc_push(-100); /* dummy */
    push_adc_n(-5, 10);
    battery_init();
    assert(battery_get_mv() == 0U);
    assert(battery_get_level_10() == 0U);

    /* Runtime spread-spectrum: 5 negative errors + 5 valid 869 samples -> averages 5 valid samples = 869 (4200 mV) */
    push_adc_n(-5, 4);
    mock_adc_push(-32768);
    push_adc_n(869, 5);
    for (int i = 0; i < 10; i++) {
        mock_advance_ms(100);
        battery_task();
    }
    assert(battery_get_mv() == battery_adc_to_mv(869U));
    assert(battery_get_level_10() == 10U);

    /* Regression (M2): 9 healthy 790 samples (3816 mV) + 1 transient -1 error must NOT drop below 3500 mV */
    push_adc_n(790, 9);
    mock_adc_push(-1);
    for (int i = 0; i < 10; i++) {
        mock_advance_ms(100);
        battery_task();
    }
    assert(battery_get_mv() == battery_adc_to_mv(790U));
    assert(battery_get_mv() >= 3800U);

    /* Runtime spread-spectrum: all 10 negative errors preserve last valid cached_mv cleanly */
    uint16_t prev_mv = battery_get_mv();
    push_adc_n(-1, 10);
    for (int i = 0; i < 10; i++) {
        mock_advance_ms(100);
        battery_task();
    }
    assert(battery_get_mv() == prev_mv);
}

/* 10. 12-bit ADC saturation at 4095 in both init burst and runtime task */
static void test_adc_12bit_saturation_4095(void) {
    /* Init burst with out-of-range high samples */
    mock_reset();
    mock_adc_push(0); /* dummy */
    push_adc_n(6000, 10);
    battery_init();
    assert(battery_get_mv() == battery_adc_to_mv(4095U));
    assert(battery_get_mv() == 19794U);
    assert(battery_get_level_10() == 10U);

    /* Runtime task with out-of-range high samples */
    push_adc_n(12000, 10);
    for (int i = 0; i < 10; i++) {
        mock_advance_ms(100);
        battery_task();
    }
    assert(battery_get_mv() == 19794U);
    assert(battery_get_level_10() == 10U);
}

/* 11. battery_is_usb_present() reflects live PA9 pin state immediately */
static void test_usb_present_live_pa9(void) {
    mock_reset();
    g_mock.adc_default   = 869;
    g_mock.pin_level[A9] = 0U;
    battery_init();
    assert(!battery_is_usb_present());

    g_mock.pin_level[A9] = 1U;
    assert(battery_is_usb_present());

    g_mock.pin_level[A9] = 0U;
    assert(!battery_is_usb_present());
}

/* 12. Re-calling battery_init() mid-accumulation resets partial ADC & debounce state */
static void test_reinit_resets_partial_state(void) {
    mock_reset();
    g_mock.adc_default   = 869;
    g_mock.pin_level[A0] = 1U;
    battery_init();

    /* Accumulate 5 ADC samples (500 ms) and 20 CHRG# LOW samples */
    g_mock.pin_level[A0] = 0U;
    push_adc_n(4095, 5);
    for (int i = 0; i < 50; i++) {
        mock_advance_ms(10);
        battery_task();
    }
    assert(battery_is_charging());

    /* Re-init with CHRG# HIGH and fresh 745 samples -> clean state */
    g_mock.pin_level[A0] = 1U;
    mock_adc_push(4095); /* dummy */
    push_adc_n(745, 10);
    battery_init();
    assert(!battery_is_charging());
    assert(battery_get_mv() == 3600U);

    /* Must take a full 10 samples (1000 ms) before next publish, not 5 */
    push_adc_n(869, 10);
    for (int i = 0; i < 9; i++) {
        mock_advance_ms(100);
        battery_task();
        assert(battery_get_mv() == 3600U);
    }
    mock_advance_ms(100);
    battery_task();
    assert(battery_get_mv() == 4200U);
}

int main(void) {
    test_init_locked_gpio_and_modes();
    test_init_initial_chrg_polarity();
    test_init_dummy_adc_sample_discarded();
    test_spread_spectrum_adc_sampling();
    test_adc_accumulator_reset_and_rounding();
    test_chrg_debounce_false_to_true();
    test_chrg_debounce_true_to_false();
    test_chrg_debounce_glitch_resets_counter();
    test_negative_adc_sample_clamping();
    test_adc_12bit_saturation_4095();
    test_usb_present_live_pa9();
    test_reinit_resets_partial_state();
    printf("test_battery_runtime: ALL 12 TESTS PASSED\n");
    return 0;
}
