// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "my9373_protocol.h"

#include <stddef.h>
#include <string.h>

/* Populated LED (row, col) lookup table matching stock firmware @0x08016463:
 *   Row 0: cols 0..13, 15           (15 LEDs -> indices 0..14)
 *   Row 1: cols 0..15               (16 LEDs -> indices 15..30)
 *   Row 2: cols 0..11, 14, 15       (14 LEDs -> indices 31..44; index 31 = Caps Lock R2C0)
 *   Row 3: cols 0, 2..15            (15 LEDs -> indices 45..59; 46 = ISO extra, 47..49 = Z, X, C)
 *   Row 4: cols 0..3, 5, 7, 11..15  (11 LEDs -> indices 60..70)
 * Total: 71 LEDs. */
static const my9373_rc_t k_my9373_led_map[MY9373_LED_COUNT] = {
    /* Row 0 (indices 0..14) */
    {0, 0},  {0, 1},  {0, 2},  {0, 3},  {0, 4},  {0, 5},  {0, 6},  {0, 7},
    {0, 8},  {0, 9},  {0, 10}, {0, 11}, {0, 12}, {0, 13}, {0, 15},

    /* Row 1 (indices 15..30) */
    {1, 0},  {1, 1},  {1, 2},  {1, 3},  {1, 4},  {1, 5},  {1, 6},  {1, 7},
    {1, 8},  {1, 9},  {1, 10}, {1, 11}, {1, 12}, {1, 13}, {1, 14}, {1, 15},

    /* Row 2 (indices 31..44) */
    {2, 0},  {2, 1},  {2, 2},  {2, 3},  {2, 4},  {2, 5},  {2, 6},  {2, 7},
    {2, 8},  {2, 9},  {2, 10}, {2, 11}, {2, 14}, {2, 15},

    /* Row 3 (indices 45..59) */
    {3, 0},  {3, 2},  {3, 3},  {3, 4},  {3, 5},  {3, 6},  {3, 7},  {3, 8},
    {3, 9},  {3, 10}, {3, 11}, {3, 12}, {3, 13}, {3, 14}, {3, 15},

    /* Row 4 (indices 60..70) */
    {4, 0},  {4, 1},  {4, 2},  {4, 3},  {4, 5},  {4, 7},
    {4, 11}, {4, 12}, {4, 13}, {4, 14}, {4, 15},
};

/* Bit-exact division-free scaling: ((v << 8) / 3) == ((v * 0xAAABU) >> 9) for all v in 0..255.
 * Replaces 2-12 cycle UDIV with single-cycle MUL + LSR on Cortex-M4. */
static inline uint16_t my9373_scale_ch(uint8_t v, bool battery_mode) {
    return battery_mode ? (uint16_t)(((uint32_t)v * 0xAAABU) >> 9) : (uint16_t)((uint16_t)v << 8);
}

#define MY9373_SLOT(r, c)                                                        \
    {                                                                            \
        (uint8_t)(r),                                                            \
        (uint8_t)((c) < 5U ? ((c) * 3U) : (c) < 10U ? (16U + ((c) - 5U) * 3U)   \
                                        : (c) < 15U ? (32U + ((c) - 10U) * 3U)   \
                                                    : 15U),                      \
        (uint8_t)((c) < 5U ? ((c) * 3U + 1U)                                     \
                  : (c) < 10U ? (16U + ((c) - 5U) * 3U + 1U)                     \
                  : (c) < 15U ? (32U + ((c) - 10U) * 3U + 1U)                    \
                              : 31U),                                            \
        (uint8_t)((c) < 5U ? ((c) * 3U + 2U)                                     \
                  : (c) < 10U ? (16U + ((c) - 5U) * 3U + 2U)                     \
                  : (c) < 15U ? (32U + ((c) - 10U) * 3U + 2U)                    \
                              : 47U),                                            \
    }

/* Precomputed O(1) LED -> framebuffer (row, r_word, g_word, b_word) LUT in Flash (.rodata) */
static const my9373_led_slot_t k_my9373_led_slots[MY9373_LED_COUNT] = {
    /* Row 0 (indices 0..14) */
    MY9373_SLOT(0, 0),  MY9373_SLOT(0, 1),  MY9373_SLOT(0, 2),  MY9373_SLOT(0, 3),
    MY9373_SLOT(0, 4),  MY9373_SLOT(0, 5),  MY9373_SLOT(0, 6),  MY9373_SLOT(0, 7),
    MY9373_SLOT(0, 8),  MY9373_SLOT(0, 9),  MY9373_SLOT(0, 10), MY9373_SLOT(0, 11),
    MY9373_SLOT(0, 12), MY9373_SLOT(0, 13), MY9373_SLOT(0, 15),
    /* Row 1 (indices 15..30) */
    MY9373_SLOT(1, 0),  MY9373_SLOT(1, 1),  MY9373_SLOT(1, 2),  MY9373_SLOT(1, 3),
    MY9373_SLOT(1, 4),  MY9373_SLOT(1, 5),  MY9373_SLOT(1, 6),  MY9373_SLOT(1, 7),
    MY9373_SLOT(1, 8),  MY9373_SLOT(1, 9),  MY9373_SLOT(1, 10), MY9373_SLOT(1, 11),
    MY9373_SLOT(1, 12), MY9373_SLOT(1, 13), MY9373_SLOT(1, 14), MY9373_SLOT(1, 15),
    /* Row 2 (indices 31..44) */
    MY9373_SLOT(2, 0),  MY9373_SLOT(2, 1),  MY9373_SLOT(2, 2),  MY9373_SLOT(2, 3),
    MY9373_SLOT(2, 4),  MY9373_SLOT(2, 5),  MY9373_SLOT(2, 6),  MY9373_SLOT(2, 7),
    MY9373_SLOT(2, 8),  MY9373_SLOT(2, 9),  MY9373_SLOT(2, 10), MY9373_SLOT(2, 11),
    MY9373_SLOT(2, 14), MY9373_SLOT(2, 15),
    /* Row 3 (indices 45..59) */
    MY9373_SLOT(3, 0),  MY9373_SLOT(3, 2),  MY9373_SLOT(3, 3),  MY9373_SLOT(3, 4),
    MY9373_SLOT(3, 5),  MY9373_SLOT(3, 6),  MY9373_SLOT(3, 7),  MY9373_SLOT(3, 8),
    MY9373_SLOT(3, 9),  MY9373_SLOT(3, 10), MY9373_SLOT(3, 11), MY9373_SLOT(3, 12),
    MY9373_SLOT(3, 13), MY9373_SLOT(3, 14), MY9373_SLOT(3, 15),
    /* Row 4 (indices 60..70) */
    MY9373_SLOT(4, 0),  MY9373_SLOT(4, 1),  MY9373_SLOT(4, 2),  MY9373_SLOT(4, 3),
    MY9373_SLOT(4, 5),  MY9373_SLOT(4, 7),  MY9373_SLOT(4, 11), MY9373_SLOT(4, 12),
    MY9373_SLOT(4, 13), MY9373_SLOT(4, 14), MY9373_SLOT(4, 15),
};

void my9373_fb_clear(my9373_framebuffer_t *fb) {
    if (fb == NULL) {
        return;
    }
    memset(fb->words, 0, sizeof(fb->words));
}

void my9373_fb_set_rc(my9373_framebuffer_t *fb, uint8_t row, uint8_t col,
                      uint8_t r, uint8_t g, uint8_t b, bool battery_mode) {
    if (fb == NULL || row >= MY9373_ROWS || col >= MY9373_COLS) {
        return;
    }

    uint16_t r16 = my9373_scale_ch(r, battery_mode);
    uint16_t g16 = my9373_scale_ch(g, battery_mode);
    uint16_t b16 = my9373_scale_ch(b, battery_mode);

    uint16_t *line = fb->words[row];

    if (col < 5U) {
        uint8_t base = (uint8_t)(col * 3U);
        line[base + 0U] = r16;
        line[base + 1U] = g16;
        line[base + 2U] = b16;
    } else if (col < 10U) {
        uint8_t base = (uint8_t)(16U + (col - 5U) * 3U);
        line[base + 0U] = r16;
        line[base + 1U] = g16;
        line[base + 2U] = b16;
    } else if (col < 15U) {
        uint8_t base = (uint8_t)(32U + (col - 10U) * 3U);
        line[base + 0U] = r16;
        line[base + 1U] = g16;
        line[base + 2U] = b16;
    } else {
        /* Col 15 is split across the 16th channel of all three MY9373 chips:
         * Chip 0 ch15 (+0x1E) = R, Chip 1 ch15 (+0x3E) = G, Chip 2 ch15 (+0x5E) = B. */
        line[15U] = r16;
        line[31U] = g16;
        line[47U] = b16;
    }
}

void my9373_fb_set_led(my9373_framebuffer_t *fb, uint8_t led_index,
                       uint8_t r, uint8_t g, uint8_t b, bool battery_mode) {
    if (fb == NULL || led_index >= MY9373_LED_COUNT) {
        return;
    }
    const my9373_led_slot_t slot = k_my9373_led_slots[led_index];
    uint16_t               *line = fb->words[slot.row];
    line[slot.r_idx]             = my9373_scale_ch(r, battery_mode);
    line[slot.g_idx]             = my9373_scale_ch(g, battery_mode);
    line[slot.b_idx]             = my9373_scale_ch(b, battery_mode);
}

void my9373_serialize_row_spi(const my9373_framebuffer_t *fb, uint8_t row,
                              uint16_t out[MY9373_WORDS_PER_ROW]) {
    if (out == NULL) {
        return;
    }
    if (fb == NULL || row >= MY9373_ROWS) {
        memset(out, 0, MY9373_WORDS_PER_ROW * sizeof(uint16_t));
        return;
    }

    const uint16_t *line = fb->words[row];
    uint8_t         dst  = 0U;

    /* Chip 2 backwards: words[47] down to words[32] */
    for (int i = 47; i >= 32; --i) {
        out[dst++] = line[i];
    }
    /* Chip 1 backwards: words[31] down to words[16] */
    for (int i = 31; i >= 16; --i) {
        out[dst++] = line[i];
    }
    /* Chip 0 backwards: words[15] down to words[0] */
    for (int i = 15; i >= 0; --i) {
        out[dst++] = line[i];
    }
}

void my9373_build_config_burst(uint16_t out[6]) {
    if (out == NULL) {
        return;
    }
    for (uint8_t chip = 0U; chip < MY9373_CHIPS_PER_ROW; ++chip) {
        out[chip * 2U + 0U] = MY9373_CFG_WORD0;
        out[chip * 2U + 1U] = MY9373_CFG_WORD1;
    }
}

bool my9373_led_to_rc(uint8_t led_index, my9373_rc_t *out) {
    if (out == NULL || led_index >= MY9373_LED_COUNT) {
        return false;
    }
    *out = k_my9373_led_map[led_index];
    return true;
}

bool my9373_led_to_slot(uint8_t led_index, my9373_led_slot_t *out) {
    if (out == NULL || led_index >= MY9373_LED_COUNT) {
        return false;
    }
    *out = k_my9373_led_slots[led_index];
    return true;
}
