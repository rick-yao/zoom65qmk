// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

// Zoom65 V2 Wireless RGB uses a 16 MHz external HSE crystal (verified from
// stock firmware ClockInit @ 0x08003650 / 0x080036e4).
#define AT32_HEXTCLK 16000000

#include_next <board.h>

// Actual MCU on Zoom65 V2 Wireless RGB PCB is AT32F415RBT7 (LQFP64, 128KB Flash 1KB sectors, 32KB SRAM)
// Verified live via AT32 ROM DFU descriptor: "@Internal Flash /0x08000000/ 128*1Kg"
#undef AT32F415KB
#define AT32F415RB
