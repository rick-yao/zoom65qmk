// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MY9373_ROWS           5
#define MY9373_COLS           16
#define MY9373_WORDS_PER_CHIP 16
#define MY9373_CHIPS_PER_ROW  3
#define MY9373_WORDS_PER_ROW  (MY9373_WORDS_PER_CHIP * MY9373_CHIPS_PER_ROW) /* 48 uint16_t = 96 bytes */

#define MY9373_CFG_WORD0      0x003AU
#define MY9373_CFG_WORD1      0x923FU

/* Exact count of populated (non-255) LED positions in stock map @0x08016463:
 * Row 0 (15) + Row 1 (16) + Row 2 (14) + Row 3 (15) + Row 4 (11) = 71 LEDs. */
#define MY9373_LED_COUNT      71

typedef struct {
    uint16_t words[MY9373_ROWS][MY9373_WORDS_PER_ROW];
} my9373_framebuffer_t;

typedef struct {
    uint8_t row;
    uint8_t col;
} my9373_rc_t;

typedef struct {
    uint8_t row;
    uint8_t r_idx;
    uint8_t g_idx;
    uint8_t b_idx;
} my9373_led_slot_t;

/* Zero the entire 5x48-word MY9373 framebuffer. */
void my9373_fb_clear(my9373_framebuffer_t *fb);

/* Write an RGB color to (row, col) using the exact non-linear 3x MY9373
 * channel layout verified on real Zoom65 V2 hardware (Lamp Test W->R->G->B):
 *   Cols 0..4   -> Chip 0: base = col * 3          -> [base+0]=R, [base+1]=G, [base+2]=B
 *   Cols 5..9   -> Chip 1: base = 16 + (col-5)*3   -> [base+0]=R, [base+1]=G, [base+2]=B
 *   Cols 10..14 -> Chip 2: base = 32 + (col-10)*3  -> [base+0]=R, [base+1]=G, [base+2]=B
 *   Col 15      -> Split across 16th channel of all 3 chips:
 *                  [15]=R (+0x1E), [31]=G (+0x3E), [47]=B (+0x5E)
 * 8-bit color values are scaled by << 8; in battery_mode each 16-bit value is divided by 3. */
void my9373_fb_set_rc(my9373_framebuffer_t *fb, uint8_t row, uint8_t col,
                      uint8_t r, uint8_t g, uint8_t b, bool battery_mode);

/* O(1) branchless fast path using precomputed LED->(row, r, g, b) slot LUT & division-free scaling. */
void my9373_fb_set_led(my9373_framebuffer_t *fb, uint8_t led_index,
                       uint8_t r, uint8_t g, uint8_t b, bool battery_mode);

/* Serialize one row (48 uint16_t) in exact SPI1 transmission order (@0x0800b868..0x0800b882):
 *   Chip 2 backwards: words[47] down to words[32] (16 words)
 *   Chip 1 backwards: words[31] down to words[16] (16 words)
 *   Chip 0 backwards: words[15] down to words[0]  (16 words) */
void my9373_serialize_row_spi(const my9373_framebuffer_t *fb, uint8_t row,
                              uint16_t out[MY9373_WORDS_PER_ROW]);

/* Build the 6-word (3 chips x 2 words) MY9373 configuration burst: {0x003A, 0x923F} x 3. */
void my9373_build_config_burst(uint16_t out[6]);

/* Map sequential LED index (0..MY9373_LED_COUNT-1) to (row, col) matching stock LED map @0x08016463.
 * Returns false if led_index >= MY9373_LED_COUNT or out is NULL. */
bool my9373_led_to_rc(uint8_t led_index, my9373_rc_t *out);
bool my9373_led_to_slot(uint8_t led_index, my9373_led_slot_t *out);

#ifdef __cplusplus
}
#endif
