// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "mock_env.h"
#include "blackbox.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/* Host test helpers exposed by blackbox.c under ZOOM65_HOST_TEST */
void blackbox_test_reset_all(void);
void blackbox_test_set_fault_regs(uint32_t cfsr, uint32_t hfsr, uint32_t bfar, uint32_t mmfar);

/* 1. Cold boot initializes clean store with valid CRC; warm boot preserves entries & increments boot_count */
static void test_cold_and_warm_boot_preservation(void) {
    mock_reset();
    blackbox_test_reset_all();

    /* Cold boot (corrupt 0xA5 RAM) -> boot_count == 1, entry_count == 0, valid CRC */
    blackbox_init();
    const blackbox_store_t *ram = blackbox_get_ram_store();
    assert(blackbox_validate_store(ram));
    assert(ram->hdr.boot_count == 1U);
    assert(ram->hdr.entry_count == 0U);
    assert(ram->hdr.total_events == 0U);
    assert(ram->hdr.flags == 0U);

    /* Log 2 events */
    g_mock.now_ms = 123;
    blackbox_log(BB_EVT_BOOT, 0x03U, 1U);
    g_mock.now_ms = 456;
    blackbox_log(BB_EVT_BT_EVENT_HEX, 2U, 0x0004U);
    assert(ram->hdr.entry_count == 2U);
    assert(ram->hdr.total_events == 2U);
    assert(blackbox_validate_store(ram));

    /* Simulate soft reset (RAM preserved, blackbox_init() called again) */
    blackbox_init();
    assert(blackbox_validate_store(ram));
    assert(ram->hdr.boot_count == 2U);
    assert(ram->hdr.entry_count == 2U);
    assert(ram->entries[0].time_ms == 123U && ram->entries[0].event_id == BB_EVT_BOOT);
    assert(ram->entries[1].time_ms == 456U && ram->entries[1].arg1 == 0x0004U);
}

/* 2. Ring buffer wrap-around across > 120 events preserves exact newest 120 entries */
static void test_ring_buffer_wraparound(void) {
    mock_reset();
    blackbox_test_reset_all();
    blackbox_init();

    for (uint16_t i = 0; i < 200U; i++) {
        g_mock.now_ms = (uint32_t)i * 10U;
        blackbox_log(BB_EVT_BT_STATE, (uint8_t)(i & 0xFFU), i);
    }

    const blackbox_store_t *ram = blackbox_get_ram_store();
    assert(blackbox_validate_store(ram));
    assert(ram->hdr.entry_count == BLACKBOX_MAX_ENTRIES);
    assert(ram->hdr.total_events == 200U);
    assert(ram->hdr.write_idx == (200U % BLACKBOX_MAX_ENTRIES));

    /* Oldest retained entry is at write_idx -> event #80 (200 - 120) */
    uint16_t oldest_idx = ram->hdr.write_idx;
    assert(ram->entries[oldest_idx].arg1 == 80U);
    assert(ram->entries[oldest_idx].time_ms == 800U);

    /* Newest entry is at (write_idx - 1) -> event #199 */
    uint16_t newest_idx = (uint16_t)((ram->hdr.write_idx + BLACKBOX_MAX_ENTRIES - 1U) % BLACKBOX_MAX_ENTRIES);
    assert(ram->entries[newest_idx].arg1 == 199U);
    assert(ram->entries[newest_idx].time_ms == 1990U);
}

/* 3. CRC validation catches single-bit corruption in header or payload */
static void test_crc_tamper_detection(void) {
    mock_reset();
    blackbox_test_reset_all();
    blackbox_init();
    blackbox_log(BB_EVT_OS_MODE, 1U, 0U);

    blackbox_store_t copy;
    memcpy(&copy, blackbox_get_ram_store(), sizeof(copy));
    assert(blackbox_validate_store(&copy));

    /* Flip 1 bit in entry payload */
    copy.entries[0].arg0 ^= 0x01U;
    assert(!blackbox_validate_store(&copy));
    copy.entries[0].arg0 ^= 0x01U;
    assert(blackbox_validate_store(&copy));

    /* Corrupt magic / version / bounds */
    copy.hdr.magic ^= 1U;
    assert(!blackbox_validate_store(&copy));
    copy.hdr.magic ^= 1U;

    copy.hdr.write_idx = BLACKBOX_MAX_ENTRIES;
    copy.hdr.crc32     = blackbox_compute_crc(&copy);
    assert(!blackbox_validate_store(&copy));

    assert(!blackbox_validate_store(NULL));
    assert(blackbox_compute_crc(NULL) == 0U);
}

/* 4. Fault capture records full Cortex-M4 exception context and persists to Flash */
static void test_fault_capture_and_flash_persistence(void) {
    mock_reset();
    blackbox_test_reset_all();
    blackbox_init();
    g_mock.now_ms = 5000U;
    blackbox_log(BB_EVT_BT_CMD, 1U, 2U);

    /* Flash starts erased (invalid) */
    assert(!blackbox_validate_store(blackbox_get_flash_store()));

    /* Fake Cortex-M4 stacked frame: R0, R1, R2, R3, R12, LR, PC, xPSR */
    const uint32_t frame[8] = {
        0x11111111U, 0x22222222U, 0x33333333U, 0x44444444U,
        0x55555555U, 0x08005433U, 0x08004320U, 0x61000000U
    };
    blackbox_test_set_fault_regs(0x00008200U, 0x40000000U, 0xDEADBEEFU, 0x00000000U);

    g_mock.now_ms = 5123U;
    blackbox_record_fault_and_save(BB_FAULT_HARDFAULT, frame, 0x200003A0U);

    const blackbox_store_t *fl = blackbox_get_flash_store();
    assert(blackbox_validate_store(fl));
    assert((fl->hdr.flags & BLACKBOX_FLAG_CRASH) != 0U);
    assert((fl->hdr.flags & BLACKBOX_FLAG_FLASH_SAVED) != 0U);
    assert(fl->hdr.last_fault_type == BB_FAULT_HARDFAULT);
    assert(fl->hdr.fault_lr == 0x08005433U);
    assert(fl->hdr.fault_pc == 0x08004320U);
    assert(fl->hdr.fault_psr == 0x61000000U);
    assert(fl->hdr.fault_sp == 0x200003A0U);
    assert(fl->hdr.fault_cfsr == 0x00008200U);
    assert(fl->hdr.fault_hfsr == 0x40000000U);
    assert(fl->hdr.fault_bfar == 0xDEADBEEFU);
    assert(fl->hdr.entry_count == 2U);
    assert(fl->entries[1].event_id == BB_EVT_FAULT);
    assert(fl->entries[1].arg0 == BB_FAULT_HARDFAULT);
    assert(fl->entries[1].arg1 == 0x4320U);

    /* Erase Flash clears persisted crash cleanly */
    assert(blackbox_erase_flash());
    assert(!blackbox_validate_store(blackbox_get_flash_store()));
}

/* 5. Raw HID 0xFB protocol: Info, 37-page RAM & Flash readout, Snapshot, Clear RAM/Flash */
static void test_raw_hid_protocol_full_roundtrip(void) {
    mock_reset();
    blackbox_test_reset_all();
    blackbox_init();

    g_mock.now_ms = 9001U;
    blackbox_log(BB_EVT_BOOT, 3U, 1U);
    blackbox_log(BB_EVT_BAT_SAMPLE, 10U, 4180U);

    /* Non-0xFB commands must return false (untouched) */
    uint8_t pkt[32];
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = 0x01U;
    assert(!blackbox_handle_raw_hid(pkt, 32U, 4180U, 2U, 1U, 3U));

    /* 0x04 Snapshot -> writes to Flash */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = BLACKBOX_HID_CMD;
    pkt[1] = BLACKBOX_HID_SUB_SNAPSHOT;
    assert(blackbox_handle_raw_hid(pkt, 32U, 4180U, 2U, 1U, 3U));
    assert(pkt[2] == 0x00U);
    assert(blackbox_validate_store(blackbox_get_flash_store()));

    /* 0x01 Info -> reports live telemetry + flash valid bit */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = BLACKBOX_HID_CMD;
    pkt[1] = BLACKBOX_HID_SUB_INFO;
    assert(blackbox_handle_raw_hid(pkt, 32U, 4180U, 2U, 3U, 3U));
    assert(pkt[2] == 0x00U);
    assert(pkt[3] == BLACKBOX_VERSION);
    assert((pkt[15] & 0x80U) != 0U); /* Flash valid */
    assert((uint16_t)(pkt[20] | (pkt[21] << 8)) == 4180U);
    assert(pkt[22] == 2U && pkt[23] == 3U && pkt[24] == 3U);
    assert(pkt[25] == BLACKBOX_HID_PAGE_COUNT);

    /* 0x02 Read all 37 pages of RAM store and compare byte-for-byte */
    uint8_t reassembled[BLACKBOX_STORE_SIZE];
    memset(reassembled, 0, sizeof(reassembled));
    for (uint8_t p = 0; p < BLACKBOX_HID_PAGE_COUNT; p++) {
        memset(pkt, 0, sizeof(pkt));
        pkt[0] = BLACKBOX_HID_CMD;
        pkt[1] = BLACKBOX_HID_SUB_READ_RAM;
        pkt[2] = p;
        assert(blackbox_handle_raw_hid(pkt, 32U, 4180U, 2U, 3U, 3U));
        assert(pkt[2] == p);
        uint8_t chunk = pkt[3];
        assert(chunk > 0U && chunk <= BLACKBOX_HID_CHUNK_BYTES);
        memcpy(reassembled + (size_t)p * BLACKBOX_HID_CHUNK_BYTES, pkt + 4, chunk);
    }
    assert(memcmp(reassembled, blackbox_get_ram_store(), BLACKBOX_STORE_SIZE) == 0);

    /* 0x03 Read all 37 pages of Flash store and compare byte-for-byte */
    memset(reassembled, 0, sizeof(reassembled));
    for (uint8_t p = 0; p < BLACKBOX_HID_PAGE_COUNT; p++) {
        memset(pkt, 0, sizeof(pkt));
        pkt[0] = BLACKBOX_HID_CMD;
        pkt[1] = BLACKBOX_HID_SUB_READ_FL;
        pkt[2] = p;
        assert(blackbox_handle_raw_hid(pkt, 32U, 4180U, 2U, 3U, 3U));
        uint8_t chunk = pkt[3];
        memcpy(reassembled + (size_t)p * BLACKBOX_HID_CHUNK_BYTES, pkt + 4, chunk);
    }
    assert(memcmp(reassembled, blackbox_get_flash_store(), BLACKBOX_STORE_SIZE) == 0);

    /* Out-of-range page returns 0xFF length marker cleanly */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = BLACKBOX_HID_CMD;
    pkt[1] = BLACKBOX_HID_SUB_READ_RAM;
    pkt[2] = BLACKBOX_HID_PAGE_COUNT;
    assert(blackbox_handle_raw_hid(pkt, 32U, 0, 0, 0, 0));
    assert(pkt[3] == 0xFFU);

    /* 0x05 Clear RAM preserves boot_count but zeros entries */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = BLACKBOX_HID_CMD;
    pkt[1] = BLACKBOX_HID_SUB_CLR_RAM;
    assert(blackbox_handle_raw_hid(pkt, 32U, 0, 0, 0, 0));
    assert(pkt[2] == 0x00U);
    assert(blackbox_get_ram_store()->hdr.entry_count == 0U);
    assert(blackbox_get_ram_store()->hdr.boot_count == 1U);

    /* 0x06 Clear Flash erases persisted snapshot */
    memset(pkt, 0, sizeof(pkt));
    pkt[0] = BLACKBOX_HID_CMD;
    pkt[1] = BLACKBOX_HID_SUB_CLR_FL;
    assert(blackbox_handle_raw_hid(pkt, 32U, 0, 0, 0, 0));
    assert(pkt[2] == 0x00U);
    assert(!blackbox_validate_store(blackbox_get_flash_store()));
}

/* 6. Corrupted write_idx >= BLACKBOX_MAX_ENTRIES is safely clamped without SRAM OOB */
static void test_corrupted_write_idx_oob_guard(void) {
    mock_reset();
    blackbox_test_reset_all();
    blackbox_init();

    blackbox_store_t *ram = (blackbox_store_t *)blackbox_get_ram_store();
    ram->hdr.write_idx    = BLACKBOX_MAX_ENTRIES; /* 120: would overflow entries[120] without guard */
    g_mock.now_ms         = 777U;
    blackbox_log(BB_EVT_BOOT, 1U, 42U);

    assert(blackbox_validate_store(ram));
    assert(ram->hdr.write_idx == 1U);
    assert(ram->hdr.entry_count == 1U);
    assert(ram->entries[0].event_id == BB_EVT_BOOT && ram->entries[0].arg1 == 42U);

    /* Same OOB guard in fault path */
    ram->hdr.write_idx = 500U;
    const uint32_t frame[8] = {0, 0, 0, 0, 0, 0x08001001U, 0x08002000U, 0x01000000U};
    blackbox_record_fault_and_save(BB_FAULT_BUSFAULT, frame, 0x20000100U);
    const blackbox_store_t *fl = blackbox_get_flash_store();
    assert(blackbox_validate_store(fl));
    assert(fl->hdr.write_idx == 1U);
    assert(fl->entries[0].event_id == BB_EVT_FAULT && fl->entries[0].arg0 == BB_FAULT_BUSFAULT);
}

int main(void) {
    test_cold_and_warm_boot_preservation();
    test_ring_buffer_wraparound();
    test_crc_tamper_detection();
    test_fault_capture_and_flash_persistence();
    test_raw_hid_protocol_full_roundtrip();
    test_corrupted_write_idx_oob_guard();
    printf("test_blackbox: ALL 6 TESTS PASSED\n");
    return 0;
}
