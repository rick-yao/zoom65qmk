// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "battery.h"

#include <assert.h>
#include <stdio.h>

static void test_adc_to_mv(void) {
    /* Exact boundary checks matching stock formula: ((adc * 825) >> 10) * 6 */
    assert(battery_adc_to_mv(0U) == 0U);
    assert(battery_adc_to_mv(869U) == 4200U);   /* Full LiPo ~4.20V */
    assert(battery_adc_to_mv(4095U) == 19794U); /* Max 12-bit ADC */

    /* Exhaustive check across full 12-bit ADC range (0..4095) */
    uint16_t prev = 0U;
    for (uint16_t adc = 0; adc <= 4095U; adc++) {
        uint16_t expected = (uint16_t)((((uint32_t)adc * 825U) >> 10) * 6U);
        uint16_t got      = battery_adc_to_mv(adc);
        assert(got == expected);
        assert(got >= prev);
        prev = got;
    }

    /* Overflow saturation check for pathological uint16_t inputs */
    assert(battery_adc_to_mv(65535U) == UINT16_MAX);
}

static void test_mv_to_level_10(void) {
    /* Verify every single threshold boundary in the stock 10-step battery table */
    assert(battery_mv_to_level_10(4300U) == 10U);
    assert(battery_mv_to_level_10(4100U) == 10U);
    assert(battery_mv_to_level_10(4099U) == 9U);

    assert(battery_mv_to_level_10(4000U) == 9U);
    assert(battery_mv_to_level_10(3999U) == 8U);

    assert(battery_mv_to_level_10(3980U) == 8U);
    assert(battery_mv_to_level_10(3979U) == 7U);

    assert(battery_mv_to_level_10(3920U) == 7U);
    assert(battery_mv_to_level_10(3919U) == 6U);

    assert(battery_mv_to_level_10(3860U) == 6U);
    assert(battery_mv_to_level_10(3859U) == 5U);

    assert(battery_mv_to_level_10(3820U) == 5U);
    assert(battery_mv_to_level_10(3819U) == 4U);

    assert(battery_mv_to_level_10(3790U) == 4U);
    assert(battery_mv_to_level_10(3789U) == 3U);

    assert(battery_mv_to_level_10(3740U) == 3U);
    assert(battery_mv_to_level_10(3739U) == 2U);

    assert(battery_mv_to_level_10(3680U) == 2U);
    assert(battery_mv_to_level_10(3679U) == 1U);

    assert(battery_mv_to_level_10(3500U) == 1U);
    assert(battery_mv_to_level_10(3499U) == 0U);
    assert(battery_mv_to_level_10(0U) == 0U);

    /* Monotonicity across 0..5000 mV */
    uint8_t prev = 0U;
    for (uint16_t mv = 0; mv <= 5000U; mv++) {
        uint8_t lvl = battery_mv_to_level_10(mv);
        assert(lvl <= 10U);
        assert(lvl >= prev);
        prev = lvl;
    }
}

static void test_mv_to_level_4(void) {
    /* Verify every single threshold boundary in the stock 4-step battery table */
    assert(battery_mv_to_level_4(4200U) == 4U);
    assert(battery_mv_to_level_4(3830U) == 4U);
    assert(battery_mv_to_level_4(3829U) == 3U);

    assert(battery_mv_to_level_4(3690U) == 3U);
    assert(battery_mv_to_level_4(3689U) == 2U);

    assert(battery_mv_to_level_4(3590U) == 2U);
    assert(battery_mv_to_level_4(3589U) == 1U);

    assert(battery_mv_to_level_4(3500U) == 1U);
    assert(battery_mv_to_level_4(3499U) == 0U);
    assert(battery_mv_to_level_4(0U) == 0U);

    /* Monotonicity across 0..5000 mV */
    uint8_t prev = 0U;
    for (uint16_t mv = 0; mv <= 5000U; mv++) {
        uint8_t lvl = battery_mv_to_level_4(mv);
        assert(lvl <= 4U);
        assert(lvl >= prev);
        prev = lvl;
    }
}

static void test_host_stubs(void) {
    battery_init();
    battery_task();
    assert(battery_get_mv() == 0U);
    assert(battery_get_level_10() == 0U);
    assert(!battery_is_charging());
    assert(!battery_is_usb_present());
}

int main(void) {
    test_adc_to_mv();
    test_mv_to_level_10();
    test_mv_to_level_4();
    test_host_stubs();
    printf("test_battery: ALL TESTS PASSED\n");
    return 0;
}
