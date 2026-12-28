// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include_next <mcuconf.h>

// 16 MHz HEXT * 9 = 144 MHz SYSCLK, APB1 = 72 MHz, APB2 = 72 MHz, USB = 144 / 3 = 48 MHz
// Matches stock firmware CRM->CFG |= 0x001D0000 (PLLRCS=HEXT, PLLHEXTDIV=1, PLLMULT=9).
#undef AT32_PLLMULT_VALUE
#define AT32_PLLMULT_VALUE 9

#undef AT32_PLL_NS_VALUE
#define AT32_PLL_NS_VALUE 36

#undef AT32_USBDIV
#define AT32_USBDIV AT32_USBDIV_DIV3

// Bluetooth UART module on USART2 (PA2=TX, PA3=RX, 115200 8N1)
#undef AT32_SERIAL_USE_USART2
#define AT32_SERIAL_USE_USART2 TRUE

// MY9373 RGB GCLK PWM on TMR1_CH1 (PA8, 2 MHz)
#undef AT32_PWM_USE_TMR1
#define AT32_PWM_USE_TMR1 TRUE

// MY9373 5-row multiplexing periodic timer on TMR3 (ChibiOS ST uses TMR2)
#undef AT32_GPT_USE_TMR3
#define AT32_GPT_USE_TMR3 TRUE
#undef AT32_IRQ_TMR3_PRIORITY
#define AT32_IRQ_TMR3_PRIORITY 6

// Battery voltage sampling on ADC1 Channel 13 (PC3)
#undef AT32_ADC_USE_ADC1
#define AT32_ADC_USE_ADC1 TRUE
