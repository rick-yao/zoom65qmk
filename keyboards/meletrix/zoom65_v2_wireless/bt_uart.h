// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "bt_protocol.h"

void            bt_uart_select_and_connect(uint8_t channel);
void            bt_uart_start_pairing(uint8_t channel);
void            bt_uart_request_boot_reconnect(void);
void            bt_uart_disconnect(void);
void            bt_uart_enter_deepsleep(void);
void            bt_uart_cancel_deepsleep(void);
bool            bt_uart_is_sleep_pending(void);
bt_conn_state_t bt_uart_get_state(void);
uint8_t         bt_uart_get_channel(void);
