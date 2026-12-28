// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "mock_env.h"
#include "config.h"
#include "my9373_rgb.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

extern const rgb_matrix_driver_t rgb_matrix_driver;
extern led_config_t              g_led_config;

static const pin_t k_rows[MY9373_ROWS] = {C8, C7, C6, B10, F5};

static int count_active_rows(uint8_t *out_active_row) {
    int cnt = 0;
    for (uint8_t r = 0; r < MY9373_ROWS; r++) {
        if (g_mock.pin_level[k_rows[r]] != 0U) {
            cnt++;
            if (out_active_row != NULL) {
                *out_active_row = r;
            }
        }
    }
    return cnt;
}

/* 1. Early GPIO safety: pulls PB2 and all 5 row PMOS pins LOW before rgb_matrix_init() */
static void test_early_gpio_safe(void) {
    mock_reset();
    /* Initially mock_reset() mimics GENERIC_AT32_F415XX INPUT_PULLUP (HIGH) */
    assert(g_mock.pin_level[B2] == 1U);
    for (uint8_t r = 0; r < MY9373_ROWS; r++) {
        assert(g_mock.pin_level[k_rows[r]] == 1U);
    }

    my9373_early_gpio_safe();

    assert(g_mock.lock_depth == 0);
    assert(g_mock.lock_calls > 0);
    assert(g_mock.pin_level[B2] == 0U);
    assert(g_mock.pin_mode[B2] == PAL_MODE_OUTPUT_PUSHPULL);
    for (uint8_t r = 0; r < MY9373_ROWS; r++) {
        assert(g_mock.pin_level[k_rows[r]] == 0U);
        assert(g_mock.pin_mode[k_rows[r]] == PAL_MODE_OUTPUT_PUSHPULL);
    }
}

/* 2. USB boot POR sequence: 18MHz SPI1, 2MHz GCLK PWM, 64us GPTD3, sync zero frame + 5-clk latch */
static void test_init_usb_por_sequence(void) {
    mock_reset();
    g_mock.pin_level[A9] = 1U; /* USB VBUS present */

    rgb_matrix_driver.init();

    assert(g_mock.lock_depth == 0);
    /* PB2 power rail ON, all 5 rows kept OFF during POR before first ISR tick */
    assert(g_mock.pin_level[B2] == 1U);
    assert(count_active_rows(NULL) == 0);

    /* 2 ms MY9373 POR wait executed */
    assert(g_mock.total_wait_ms == 2U);

    /* SPI1 configured: 16-bit Master, MDIV_0 (DIV4 = 18 MHz), SWCSEN | SWCSIL | FBN | SPIEN */
    uint32_t expected_spi = SPI_CTRL1_MSTEN | SPI_CTRL1_MDIV_0 | SPI_CTRL1_SWCSEN |
                            SPI_CTRL1_SWCSIL | SPI_CTRL1_FBN | SPI_CTRL1_SPIEN;
    assert(SPI1->CTRL1 == expected_spi);
    assert((CRM->APB2EN & CRM_APB2EN_SPI1EN) != 0U);
    assert((CRM->APB2RST & CRM_APB2RST_SPI1RST) == 0U);

    /* PWMD1: 144 MHz / 72 = 2.000 MHz, 50% duty = 36 */
    assert(g_mock.pwm_running);
    assert(g_mock.pwm_freq == AT32_TMRCLK2);
    assert(g_mock.pwm_period == 72U);
    assert(g_mock.pwm_duty == 36U);

    /* GPTD3: 1 MHz tick, 64 us period (15.625 kHz) */
    assert(g_mock.gpt_running);
    assert(g_mock.gpt_freq == 1000000U);
    assert(g_mock.gpt_interval == 64U);
    assert(g_mock.gpt_cb != NULL);

    /* Sync POR zero frame: 1 config LE pulse + 5 row LE pulses + 1 global latch LE pulse = 7,
     * and exact 5 rising SCK edges during global latch! */
    assert(g_mock.le_pulse_count == 7U);
    assert(g_mock.latch_sck_edges == 5U);
    assert(g_mock.pin_level[A4] == 0U);
    assert(((GPIOA->CFGLR >> 20U) & 0xFU) == 0xBU); /* PA5 restored to AF PP */
    assert(((GPIOA->CFGHR >> 0U) & 0xFU) == 0xBU);  /* PA8 in AF PP */
}

/* 3. Battery boot (PA9=0) initializes immediately in 1/3 current-limit mode before first frame */
static void test_init_battery_boot_current_limit(void) {
    mock_reset();
    g_mock.pin_level[A9] = 0U; /* Unplugged / battery */

    rgb_matrix_driver.init();
    assert(g_mock.pin_level[B2] == 1U);

    /* Set LED 0 (Row 0 Col 0) to full white; flush should shift battery-scaled values (0x5555) */
    rgb_matrix_driver.set_color(0, 255, 255, 255);
    rgb_matrix_driver.flush();
    /* Last SPI1->DT written on Row 4 Col 0 is 0; test directly via setting Row 4 Col 0 (LED 60) */
    g_mock.gpt_cb(&GPTD3);
    g_mock.gpt_cb(&GPTD3);
    g_mock.gpt_cb(&GPTD3);
    g_mock.gpt_cb(&GPTD3);
    g_mock.gpt_cb(&GPTD3); /* latch clears s_frame_pending */

    rgb_matrix_driver.set_color(60, 0x90, 0xC0, 0xFF); /* Row 4 Col 0 -> last 3 words sent in Row 4 */
    rgb_matrix_driver.flush();
    /* Last word shifted out of Row 4 is line[0] = G = (0xC0 << 8) / 3 = 0x4000 */
    assert(SPI1->DT == 0x4000U);
}

/* 4. ISR 5-row round-robin, single-row mutual exclusion, and GPIOA sentinel preservation */
static void test_scan_isr_round_robin_and_gpioa_safety(void) {
    mock_reset();
    g_mock.pin_level[A9] = 1U;
    rgb_matrix_driver.init();

    /* Save non-PA8 CFGHR bits [31:4] (includes PA10 col0, PA15 row1) and non-PA5 CFGLR bits */
    uint32_t cfghr_other_before = GPIOA->CFGHR & ~0xFU;
    uint32_t cfglr_other_before = GPIOA->CFGLR & ~(0xFU << 20U);

    /* Expected row sequence starting from s_active_row=0: 1, 2, 3, 4, 0, 1, 2, 3, 4, 0... */
    const uint8_t expected_seq[15] = {1, 2, 3, 4, 0, 1, 2, 3, 4, 0, 1, 2, 3, 4, 0};
    for (int tick = 0; tick < 15; tick++) {
        g_mock.gpt_cb(&GPTD3);

        uint8_t active = 255;
        assert(count_active_rows(&active) == 1);
        assert(active == expected_seq[tick]);

        /* ISR locks balanced */
        assert(g_mock.isr_lock_depth == 0);
        assert(g_mock.isr_lock_calls > 0);

        /* PA8 and PA5 restored to AF PP (0xB), adjacent GPIOA pins 100% untouched */
        assert(((GPIOA->CFGHR >> 0U) & 0xFU) == 0xBU);
        assert(((GPIOA->CFGLR >> 20U) & 0xFU) == 0xBU);
        assert((GPIOA->CFGHR & ~0xFU) == cfghr_other_before);
        assert((GPIOA->CFGLR & ~(0xFU << 20U)) == cfglr_other_before);
    }
}

/* 5. Mid-frame latch prevention (Audit M1): NEVER latches on rows 0..3, ONLY on Row 4 -> Row 0 */
static void test_frame_boundary_latch_only(void) {
    mock_reset();
    g_mock.pin_level[A9] = 1U;
    rgb_matrix_driver.init();

    /* Advance 1 tick so s_active_row == 1 */
    g_mock.gpt_cb(&GPTD3);
    uint8_t active = 255;
    assert(count_active_rows(&active) == 1 && active == 1U);

    uint32_t edges_before = g_mock.latch_sck_edges;
    rgb_matrix_driver.set_color(0, 100, 150, 200);
    rgb_matrix_driver.flush();

    /* Tick 1 -> row 2: must NOT latch yet */
    g_mock.gpt_cb(&GPTD3);
    assert(count_active_rows(&active) == 1 && active == 2U);
    assert(g_mock.latch_sck_edges == edges_before);

    /* Tick 2 -> row 3: must NOT latch yet */
    g_mock.gpt_cb(&GPTD3);
    assert(count_active_rows(&active) == 1 && active == 3U);
    assert(g_mock.latch_sck_edges == edges_before);

    /* Tick 3 -> row 4: must NOT latch yet */
    g_mock.gpt_cb(&GPTD3);
    assert(count_active_rows(&active) == 1 && active == 4U);
    assert(g_mock.latch_sck_edges == edges_before);

    /* Tick 4 -> Row 4 wraps to Row 0: MUST execute exact 5-clock global latch now! */
    g_mock.gpt_cb(&GPTD3);
    assert(count_active_rows(&active) == 1 && active == 0U);
    assert(g_mock.latch_sck_edges == edges_before + 5U);

    /* Subsequent Row 4 -> Row 0 wrap without another flush must NOT latch again */
    for (int i = 0; i < 5; i++) {
        g_mock.gpt_cb(&GPTD3);
    }
    assert(g_mock.latch_sck_edges == edges_before + 5U);
}

/* 6. Flush busy-skip when previous frame is still waiting for ISR latch */
static void test_flush_skips_while_frame_pending(void) {
    mock_reset();
    g_mock.pin_level[A9] = 1U;
    rgb_matrix_driver.init();

    /* First flush marks s_frame_pending = true */
    rgb_matrix_driver.set_color(1, 255, 0, 0);
    uint32_t le_before = g_mock.le_pulse_count;
    rgb_matrix_driver.flush();
    assert(g_mock.le_pulse_count == le_before + 6U); /* 1 cfg + 5 rows */

    /* Change another LED and call flush() before ISR latches -> must skip SPI transfer */
    rgb_matrix_driver.set_color(2, 0, 255, 0);
    uint32_t le_mid = g_mock.le_pulse_count;
    rgb_matrix_driver.flush();
    assert(g_mock.le_pulse_count == le_mid);

    /* Let ISR wrap to Row 0 to consume s_frame_pending */
    for (int i = 0; i < 5; i++) {
        g_mock.gpt_cb(&GPTD3);
    }

    /* Now next flush() succeeds cleanly */
    uint32_t le_after_isr = g_mock.le_pulse_count;
    rgb_matrix_driver.flush();
    assert(g_mock.le_pulse_count == le_after_isr + 6U);
}

/* 7. Power-off / power-on teardown and clean recovery (Audit H3 + SPI1 disable) */
static void test_power_off_and_recovery(void) {
    mock_reset();
    g_mock.pin_level[A9] = 1U;
    rgb_matrix_driver.init();
    g_mock.gpt_cb(&GPTD3); /* row 1 active */
    assert(count_active_rows(NULL) == 1);

    /* Cache a non-zero color */
    rgb_matrix_driver.set_color(60, 0x10, 0x20, 0x30);

    /* Power OFF */
    my9373_set_power(false);
    assert(g_mock.lock_depth == 0);
    assert(!g_mock.gpt_running);
    assert(!g_mock.pwm_running);
    assert(g_mock.pwm_duty == 0U);
    assert((SPI1->CTRL1 & SPI_CTRL1_SPIEN) == 0U);
    assert(count_active_rows(NULL) == 0);
    assert(g_mock.pin_level[B2] == 0U);
    /* No back-feeding on SPI/GCLK pins */
    assert(g_mock.pin_level[A4] == 0U);
    assert(g_mock.pin_level[A5] == 0U);
    assert(g_mock.pin_level[A7] == 0U);
    assert(g_mock.pin_level[A8] == 0U);
    assert(g_mock.pin_mode[A5] == PAL_MODE_OUTPUT_PUSHPULL);
    assert(g_mock.pin_mode[A7] == PAL_MODE_OUTPUT_PUSHPULL);
    assert(g_mock.pin_mode[A8] == PAL_MODE_OUTPUT_PUSHPULL);

    /* Idempotent second power-off and flush while unpowered are safe no-ops */
    uint32_t le_off = g_mock.le_pulse_count;
    my9373_set_power(false);
    rgb_matrix_driver.flush();
    assert(g_mock.le_pulse_count == le_off);

    /* Power ON restores PB2, POR zero frame, PWMD1, GPTD3, and marks dirty for cached LEDs */
    uint32_t wait_before = g_mock.total_wait_ms;
    my9373_set_power(true);
    assert(g_mock.pin_level[B2] == 1U);
    assert(g_mock.total_wait_ms == wait_before + 2U);
    assert(g_mock.pwm_running && g_mock.gpt_running);
    assert((SPI1->CTRL1 & SPI_CTRL1_SPIEN) != 0U);

    /* Next flush shifts cached LED 60 (Row 4 Col 0 G = 0x2000) */
    rgb_matrix_driver.flush();
    assert(SPI1->DT == 0x2000U);
}

/* 8. Dynamic battery mode toggle rebuilds framebuffer and is no-op when unchanged */
static void test_battery_mode_toggle(void) {
    mock_reset();
    g_mock.pin_level[A9] = 1U;
    rgb_matrix_driver.init();

    rgb_matrix_driver.set_color(60, 0x00, 0x90, 0x00); /* Row 4 Col 0 G = 0x9000 on USB */
    rgb_matrix_driver.flush();
    assert(SPI1->DT == 0x9000U);

    /* Complete latch */
    for (int i = 0; i < 5; i++) {
        g_mock.gpt_cb(&GPTD3);
    }

    /* Calling with same mode (false) must NOT mark dirty */
    uint32_t le_same = g_mock.le_pulse_count;
    my9373_set_battery_mode(false);
    rgb_matrix_driver.flush();
    assert(g_mock.le_pulse_count == le_same);

    /* Switching to battery mode (true) must rebuild framebuffer to 1/3 (0x9000 / 3 = 0x3000) */
    my9373_set_battery_mode(true);
    rgb_matrix_driver.flush();
    assert(SPI1->DT == 0x3000U);
}

/* 9. set_color deduplication, OOB rejection, set_color_all, and g_led_config sanity */
static void test_set_color_edge_cases_and_led_config(void) {
    mock_reset();
    g_mock.pin_level[A9] = 1U;
    rgb_matrix_driver.init();

    /* Flush initial dirty state and latch */
    rgb_matrix_driver.flush();
    for (int i = 0; i < 5; i++) {
        g_mock.gpt_cb(&GPTD3);
    }

    /* Setting identical color (0,0,0) must not trigger redundant SPI flush */
    uint32_t le_clean = g_mock.le_pulse_count;
    rgb_matrix_driver.set_color(0, 0, 0, 0);
    rgb_matrix_driver.flush();
    assert(g_mock.le_pulse_count == le_clean);

    /* Out-of-bounds indices must be safely ignored */
    rgb_matrix_driver.set_color(-1, 255, 255, 255);
    rgb_matrix_driver.set_color(MY9373_LED_COUNT, 255, 255, 255);
    rgb_matrix_driver.set_color(999, 255, 255, 255);
    rgb_matrix_driver.flush();
    assert(g_mock.le_pulse_count == le_clean);

    /* set_color_all sets all 71 LEDs cleanly */
    rgb_matrix_driver.set_color_all(0x11, 0x60, 0x22);
    rgb_matrix_driver.flush();
    assert(SPI1->DT == 0x6000U);

    /* Verify key indicator indices in g_led_config */
    assert(g_led_config.matrix_co[0][1] == 1U);   /* '1' */
    assert(g_led_config.matrix_co[0][10] == 10U); /* '0' */
    assert(g_led_config.matrix_co[2][0] == 31U);  /* Caps Lock */
    assert(g_led_config.matrix_co[2][12] == NO_LED); /* Encoder press */
    assert(g_led_config.matrix_co[3][2] == 46U);  /* Z (BT1) */
    assert(g_led_config.matrix_co[3][3] == 47U);  /* X (BT2) */
    assert(g_led_config.matrix_co[3][4] == 48U);  /* C (BT3) */
}

int main(void) {
    test_early_gpio_safe();
    test_init_usb_por_sequence();
    test_init_battery_boot_current_limit();
    test_scan_isr_round_robin_and_gpioa_safety();
    test_frame_boundary_latch_only();
    test_flush_skips_while_frame_pending();
    test_power_off_and_recovery();
    test_battery_mode_toggle();
    test_set_color_edge_cases_and_led_config();
    printf("test_my9373_rgb: ALL 9 TESTS PASSED\n");
    return 0;
}
