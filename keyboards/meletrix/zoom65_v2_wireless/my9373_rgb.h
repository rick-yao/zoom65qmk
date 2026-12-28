// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include "rgb_matrix_types.h"
#include "rgb_matrix_drivers.h"
#include "my9373_protocol.h"

/* Drive PB2 (RGB power MOSFET) and all 5 active-high row PMOS switches LOW as push-pull
 * outputs immediately during keyboard_pre_init_kb(), overriding the generic board.h pull-ups. */
void my9373_early_gpio_safe(void);

/* Enable or shut down the MY9373 power rail (PB2), 2 MHz GCLK (PWMD1), and 15.625 kHz
 * row-scan timer (GPTD3). Turning OFF cleanly clears all 5 row PMOS gates and I/O lines
 * to prevent battery drain, back-feeding, or stuck-ON rows during sleep/suspend/DFU. */
void my9373_set_power(bool on);

/* Switch MY9373 brightness scaling between USB power (100%) and battery power (1/3).
 * Safe to call periodically from housekeeping_task_kb(); only triggers a framebuffer
 * rebuild when the mode actually changes. */
void my9373_set_battery_mode(bool on_battery);
