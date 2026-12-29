// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * Zoom65 V2 Wireless RGB — Blackbox Flight Recorder & Crash Dump
 *
 * Plan A: 1 KB .noinit SRAM ring buffer (0x20007C00..0x20007FFF), survives soft
 *         resets / HardFaults with zero Flash wear and ~140 ns write overhead.
 * Plan B: Dedicated 1 KB internal Flash crash sector (0x0801B000..0x0801B3FF,
 *         sector 108), safely below EFL EEPROM (0x0801B800..0x0801D7FF) and
 *         factory UID block (0x0801E400). Written ONLY on fault/panic or snapshot.
 * ============================================================================ */

#define BLACKBOX_MAGIC            0x5A363542U /* "Z65B" */
#define BLACKBOX_VERSION          1U
#define BLACKBOX_MAX_ENTRIES      120U
#define BLACKBOX_STORE_SIZE       1024U
#define BLACKBOX_FLASH_ADDR       0x0801B000U /* Sector 108 (1 KB, strictly below EEPROM & UID) */
#define BLACKBOX_FLASH_SECTOR_SZ  1024U

/* Vendor Raw HID protocol over existing VIA/Vial endpoint (zero extra USB endpoints!) */
#define BLACKBOX_HID_CMD          0xFBU
#define BLACKBOX_HID_SUB_INFO     0x01U
#define BLACKBOX_HID_SUB_READ_RAM 0x02U
#define BLACKBOX_HID_SUB_READ_FL  0x03U
#define BLACKBOX_HID_SUB_SNAPSHOT 0x04U
#define BLACKBOX_HID_SUB_CLR_RAM  0x05U
#define BLACKBOX_HID_SUB_CLR_FL   0x06U
#define BLACKBOX_HID_CHUNK_BYTES  28U /* 32-byte HID packet minus 4-byte header */
#define BLACKBOX_HID_PAGE_COUNT   ((BLACKBOX_STORE_SIZE + BLACKBOX_HID_CHUNK_BYTES - 1U) / BLACKBOX_HID_CHUNK_BYTES)

/* Header flags */
#define BLACKBOX_FLAG_CRASH       (1U << 0)
#define BLACKBOX_FLAG_FLASH_SAVED (1U << 1)

/* Fault types */
typedef enum {
    BB_FAULT_NONE       = 0U,
    BB_FAULT_HARDFAULT  = 1U,
    BB_FAULT_MEMMANAGE  = 2U,
    BB_FAULT_BUSFAULT   = 3U,
    BB_FAULT_USAGEFAULT = 4U,
    BB_FAULT_PANIC      = 5U,
} blackbox_fault_t;

/* Compact flight-recorder event IDs */
typedef enum {
    BB_EVT_NONE           = 0x00U,
    BB_EVT_BOOT           = 0x01U, /* arg0: (vbus<<1)|usb_enum, arg1: boot_count */
    BB_EVT_USB_STATE      = 0x02U, /* arg0: usb_state, arg1: vbus */
    BB_EVT_HOST_SWITCH    = 0x03U, /* arg0: desired_host, arg1: active_host */
    BB_EVT_BT_INIT_STEP   = 0x04U, /* arg0: init_step, arg1: retries/ok */
    BB_EVT_BT_STATE       = 0x05U, /* arg0: bt_conn_state_t, arg1: channel */
    BB_EVT_BT_EVENT_HEX   = 0x06U, /* arg0: bt_conn_state_t, arg1: +EVENT:<hex> */
    BB_EVT_BT_CMD         = 0x07U, /* arg0: cmd_id (1=conn,2=pair,3=disconn,4=sleep,5=wake,6=reinit), arg1: channel */
    BB_EVT_BAT_SAMPLE     = 0x08U, /* arg0: level_10 | (chrg<<7), arg1: mv */
    BB_EVT_BAT_LOW_CUTOFF = 0x09U, /* arg0: 1=cutoff/0=recover, arg1: mv */
    BB_EVT_RGB_POWER      = 0x0AU, /* arg0: 1=on/0=off, arg1: reason */
    BB_EVT_OS_MODE        = 0x0BU, /* arg0: 1=mac/0=win, arg1: 0 */
    BB_EVT_DFU_JUMP       = 0x0CU, /* arg0: 1=allowed/0=blocked, arg1: vbus */
    BB_EVT_SNAPSHOT       = 0x0DU, /* arg0: 1=ok/0=fail, arg1: reason */
    BB_EVT_FAULT          = 0x0EU, /* arg0: blackbox_fault_t, arg1: pc_lo16 */
    BB_EVT_BT_RX_UNKNOWN  = 0x0FU, /* arg0: bt_conn_state_t, arg1: first 2 ASCII bytes */
} blackbox_event_id_t;

typedef struct __attribute__((packed)) {
    uint32_t time_ms;
    uint8_t  event_id;
    uint8_t  arg0;
    uint16_t arg1;
} blackbox_entry_t;

typedef struct __attribute__((packed)) {
    uint32_t magic;
    uint16_t version;
    uint16_t flags;
    uint32_t boot_count;
    uint32_t total_events;
    uint16_t write_idx;
    uint16_t entry_count;
    uint32_t last_fault_type;
    uint32_t fault_pc;
    uint32_t fault_lr;
    uint32_t fault_psr;
    uint32_t fault_cfsr;
    uint32_t fault_hfsr;
    uint32_t fault_bfar;
    uint32_t fault_mmfar;
    uint32_t fault_sp;
    uint32_t crc32;
    uint32_t reserved;
} blackbox_header_t;

typedef struct __attribute__((packed)) {
    blackbox_header_t hdr;
    blackbox_entry_t  entries[BLACKBOX_MAX_ENTRIES];
} blackbox_store_t;

_Static_assert(sizeof(blackbox_entry_t) == 8U, "blackbox_entry_t must be 8 bytes");
_Static_assert(sizeof(blackbox_header_t) == 64U, "blackbox_header_t must be 64 bytes");
_Static_assert(sizeof(blackbox_store_t) == BLACKBOX_STORE_SIZE, "blackbox_store_t must be exactly 1024 bytes");

/* Initialize or resume .noinit SRAM blackbox at boot (preserves ring across soft resets). */
void blackbox_init(void);

/* Append one compact event to .noinit SRAM ring buffer (~140 ns, ISR-safe, zero Flash wear). */
void blackbox_log(blackbox_event_id_t event_id, uint8_t arg0, uint16_t arg1);

/* Record a fatal fault (Cortex-M4 exception frame + fault regs) and persist immediately to Flash. */
void blackbox_record_fault_and_save(blackbox_fault_t fault_type, const uint32_t *stacked_frame, uint32_t fault_sp);

/* Persist current SRAM blackbox snapshot to dedicated Flash sector 0x0801B000. */
bool blackbox_save_to_flash(void);

/* Erase dedicated Flash crash sector 0x0801B000. */
bool blackbox_erase_flash(void);

/* Clear SRAM ring buffer entries (preserves boot_count). */
void blackbox_clear_ram(void);

/* Compute IEEE 802.3 CRC-32 over a blackbox_store_t (with hdr.crc32 treated as 0). */
uint32_t blackbox_compute_crc(const blackbox_store_t *store);

/* Validate magic, version, bounds, and CRC-32 of a blackbox_store_t. */
bool blackbox_validate_store(const blackbox_store_t *store);

/* Accessors for RAM and Flash stores (used by Raw HID handler and host tests). */
const blackbox_store_t *blackbox_get_ram_store(void);
const blackbox_store_t *blackbox_get_flash_store(void);

/* Handle 0xFB Raw HID vendor command in place (32-byte buffer). Returns true if handled. */
bool blackbox_handle_raw_hid(uint8_t *data, uint8_t length,
                             uint16_t bat_mv, uint8_t bt_state, uint8_t bt_channel, uint8_t usb_state);

#ifdef __cplusplus
}
#endif
