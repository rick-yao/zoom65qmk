// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "my9373_protocol.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

static void expected_col_indices(uint8_t col, uint8_t *g_idx, uint8_t *r_idx, uint8_t *b_idx) {
    if (col < 5U) {
        uint8_t base = (uint8_t)(col * 3U);
        *g_idx = (uint8_t)(base + 0U);
        *r_idx = (uint8_t)(base + 1U);
        *b_idx = (uint8_t)(base + 2U);
    } else if (col < 10U) {
        uint8_t base = (uint8_t)(16U + (col - 5U) * 3U);
        *g_idx = (uint8_t)(base + 0U);
        *r_idx = (uint8_t)(base + 1U);
        *b_idx = (uint8_t)(base + 2U);
    } else if (col < 15U) {
        uint8_t base = (uint8_t)(32U + (col - 10U) * 3U);
        *g_idx = (uint8_t)(base + 0U);
        *r_idx = (uint8_t)(base + 1U);
        *b_idx = (uint8_t)(base + 2U);
    } else {
        /* Col 15 split across 16th channel of Chip 0, Chip 1, Chip 2 */
        *g_idx = 15U;
        *r_idx = 31U;
        *b_idx = 47U;
    }
}

static void test_all_16_columns_and_scaling(void) {
    my9373_framebuffer_t fb;

    /* Exhaustively test all 5 rows x 16 columns in USB (full-scale) and battery (/3) modes */
    for (uint8_t row = 0; row < MY9373_ROWS; row++) {
        for (uint8_t col = 0; col < MY9373_COLS; col++) {
            uint8_t g_idx = 0, r_idx = 0, b_idx = 0;
            expected_col_indices(col, &g_idx, &r_idx, &b_idx);

            const uint8_t r = 0xAAU;
            const uint8_t g = 0x55U;
            const uint8_t b = 0xFFU;

            /* USB full brightness: val << 8 */
            my9373_fb_clear(&fb);
            my9373_fb_set_rc(&fb, row, col, r, g, b, false);

            assert(fb.words[row][g_idx] == (uint16_t)(g << 8));
            assert(fb.words[row][r_idx] == (uint16_t)(r << 8));
            assert(fb.words[row][b_idx] == (uint16_t)(b << 8));

            /* Verify no other word in the entire 5x48 framebuffer was modified */
            for (uint8_t rr = 0; rr < MY9373_ROWS; rr++) {
                for (uint8_t w = 0; w < MY9373_WORDS_PER_ROW; w++) {
                    if (rr == row && (w == g_idx || w == r_idx || w == b_idx)) {
                        continue;
                    }
                    assert(fb.words[rr][w] == 0U);
                }
            }

            /* Battery mode: (val << 8) / 3 */
            my9373_fb_clear(&fb);
            my9373_fb_set_rc(&fb, row, col, r, g, b, true);

            assert(fb.words[row][g_idx] == (uint16_t)(((uint16_t)g << 8) / 3U));
            assert(fb.words[row][r_idx] == (uint16_t)(((uint16_t)r << 8) / 3U));
            assert(fb.words[row][b_idx] == (uint16_t)(((uint16_t)b << 8) / 3U));
        }
    }

    /* Spot-check critical boundary columns explicitly against stock disassembly @0x0800bf74..0x0800c01c */
    my9373_fb_clear(&fb);
    my9373_fb_set_rc(&fb, 0, 4, 0x11, 0x22, 0x33, false);  /* Col 4:  words 12(G), 13(R), 14(B) */
    my9373_fb_set_rc(&fb, 0, 5, 0x44, 0x55, 0x66, false);  /* Col 5:  words 16(G), 17(R), 18(B) */
    my9373_fb_set_rc(&fb, 0, 10, 0x77, 0x88, 0x99, false); /* Col 10: words 32(G), 33(R), 34(B) */
    my9373_fb_set_rc(&fb, 0, 14, 0xA1, 0xB2, 0xC3, false); /* Col 14: words 44(G), 45(R), 46(B) */
    my9373_fb_set_rc(&fb, 0, 15, 0xD4, 0xE5, 0xF6, false); /* Col 15: split 15(G), 31(R), 47(B) */

    assert(fb.words[0][12] == 0x2200U && fb.words[0][13] == 0x1100U && fb.words[0][14] == 0x3300U);
    assert(fb.words[0][16] == 0x5500U && fb.words[0][17] == 0x4400U && fb.words[0][18] == 0x6600U);
    assert(fb.words[0][32] == 0x8800U && fb.words[0][33] == 0x7700U && fb.words[0][34] == 0x9900U);
    assert(fb.words[0][44] == 0xB200U && fb.words[0][45] == 0xA100U && fb.words[0][46] == 0xC300U);
    assert(fb.words[0][15] == 0xE500U && fb.words[0][31] == 0xD400U && fb.words[0][47] == 0xF600U);

    /* Out-of-bounds and NULL safety */
    my9373_fb_clear(NULL);
    my9373_fb_set_rc(NULL, 0, 0, 255, 255, 255, false);
    my9373_fb_set_rc(&fb, MY9373_ROWS, 0, 255, 255, 255, false);
    my9373_fb_set_rc(&fb, 0, MY9373_COLS, 255, 255, 255, false);
}

static void test_serialize_row_spi(void) {
    my9373_framebuffer_t fb;
    uint16_t             spi_out[MY9373_WORDS_PER_ROW];

    /* Fill every word in row 2 with a distinct tag (0x1000 + index) */
    my9373_fb_clear(&fb);
    for (uint16_t i = 0; i < MY9373_WORDS_PER_ROW; i++) {
        fb.words[2][i] = (uint16_t)(0x1000U + i);
    }

    my9373_serialize_row_spi(&fb, 2, spi_out);

    /* Chip 2 backwards: words[47..32] -> spi_out[0..15] */
    for (uint16_t i = 0; i < 16U; i++) {
        assert(spi_out[i] == (uint16_t)(0x1000U + (47U - i)));
    }
    /* Chip 1 backwards: words[31..16] -> spi_out[16..31] */
    for (uint16_t i = 0; i < 16U; i++) {
        assert(spi_out[16U + i] == (uint16_t)(0x1000U + (31U - i)));
    }
    /* Chip 0 backwards: words[15..0] -> spi_out[32..47] */
    for (uint16_t i = 0; i < 16U; i++) {
        assert(spi_out[32U + i] == (uint16_t)(0x1000U + (15U - i)));
    }

    /* Verify Col 15 split channels land at exact SPI output indices 0 (B), 16 (R), 32 (G) */
    my9373_fb_clear(&fb);
    my9373_fb_set_rc(&fb, 1, 15, 0x12, 0x34, 0x56, false);
    my9373_serialize_row_spi(&fb, 1, spi_out);
    assert(spi_out[0] == 0x5600U);  /* Col 15 B (word 47 -> first word of Chip 2 reversed) */
    assert(spi_out[16] == 0x1200U); /* Col 15 R (word 31 -> first word of Chip 1 reversed) */
    assert(spi_out[32] == 0x3400U); /* Col 15 G (word 15 -> first word of Chip 0 reversed) */
    for (size_t i = 0; i < MY9373_WORDS_PER_ROW; i++) {
        if (i == 0 || i == 16 || i == 32) {
            continue;
        }
        assert(spi_out[i] == 0U);
    }

    /* Invalid row clears output buffer safely */
    memset(spi_out, 0xFF, sizeof(spi_out));
    my9373_serialize_row_spi(&fb, MY9373_ROWS, spi_out);
    for (size_t i = 0; i < MY9373_WORDS_PER_ROW; i++) {
        assert(spi_out[i] == 0U);
    }
}

static void test_build_config_burst(void) {
    uint16_t cfg[6] = {0};
    my9373_build_config_burst(cfg);

    const uint16_t expected[6] = {0x003AU, 0x923FU, 0x003AU, 0x923FU, 0x003AU, 0x923FU};
    assert(memcmp(cfg, expected, sizeof(expected)) == 0);

    /* NULL safety */
    my9373_build_config_burst(NULL);
}

static void test_led_to_rc(void) {
    bool seen[MY9373_ROWS][MY9373_COLS];
    memset(seen, 0, sizeof(seen));

    for (uint8_t idx = 0; idx < MY9373_LED_COUNT; idx++) {
        my9373_rc_t rc = {255, 255};
        assert(my9373_led_to_rc(idx, &rc));
        assert(rc.row < MY9373_ROWS);
        assert(rc.col < MY9373_COLS);
        assert(!seen[rc.row][rc.col]); /* No duplicate coordinates */
        seen[rc.row][rc.col] = true;
    }

    /* Key indicator LEDs used by zoom65_v2_wireless.c */
    my9373_rc_t rc;
    assert(my9373_led_to_rc(31, &rc) && rc.row == 2 && rc.col == 0); /* Caps Lock */
    assert(my9373_led_to_rc(46, &rc) && rc.row == 3 && rc.col == 2); /* Z (BT1) */
    assert(my9373_led_to_rc(47, &rc) && rc.row == 3 && rc.col == 3); /* X (BT2) */
    assert(my9373_led_to_rc(48, &rc) && rc.row == 3 && rc.col == 4); /* C (BT3) */

    /* Number row 1..0 (indices 1..10 -> Row 0, Col 1..10) for battery check display */
    for (uint8_t col = 1; col <= 10; col++) {
        assert(my9373_led_to_rc(col, &rc) && rc.row == 0 && rc.col == col);
    }

    /* Out-of-range and NULL rejection */
    assert(!my9373_led_to_rc(MY9373_LED_COUNT, &rc));
    assert(!my9373_led_to_rc(MY9373_LED_COUNT + 1, &rc));
    assert(!my9373_led_to_rc(255, &rc));
    assert(!my9373_led_to_rc(0, NULL));
}

int main(void) {
    test_all_16_columns_and_scaling();
    test_serialize_row_spi();
    test_build_config_burst();
    test_led_to_rc();
    printf("test_my9373: ALL TESTS PASSED\n");
    return 0;
}
