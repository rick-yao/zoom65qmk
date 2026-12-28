// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

uint16_t battery_adc_to_mv(uint16_t adc_raw);
uint8_t  battery_mv_to_level_10(uint16_t mv);
uint8_t  battery_mv_to_level_4(uint16_t mv);

void     battery_init(void);
void     battery_task(void);
uint16_t battery_get_mv(void);
uint8_t  battery_get_level_10(void);
bool     battery_is_charging(void);
bool     battery_is_usb_present(void);

#ifdef __cplusplus
}
#endif
