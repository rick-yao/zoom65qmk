// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later

#include "blackbox.h"

#include <string.h>
#include "timer.h"

#ifndef BLACKBOX_HOST_TEST
#    include <ch.h>
#    include <hal.h>
#    include "my9373_rgb.h"
#endif

/* Place live 1 KB ring buffer in dedicated .blackbox_noinit (0x20007C00..0x20007FFF on AT32F415)
 * so it survives soft resets, Watchdog resets, and HardFaults without being zeroed by crt0. */
#if defined(__arm__) && !defined(BLACKBOX_HOST_TEST)
__attribute__((section(".blackbox_noinit"), aligned(4)))
#endif
static blackbox_store_t s_ram_store;

#ifdef BLACKBOX_HOST_TEST
/* Simulated 2 KB Flash sector (erased = 0xFF) for host unit tests */
static uint8_t s_mock_flash_sector[BLACKBOX_FLASH_SECTOR_SZ];
static bool    s_mock_flash_inited = false;
static uint32_t s_mock_fault_cfsr  = 0U;
static uint32_t s_mock_fault_hfsr  = 0U;
static uint32_t s_mock_fault_bfar  = 0U;
static uint32_t s_mock_fault_mmfar = 0U;

void blackbox_test_reset_all(void) {
    memset(&s_ram_store, 0xA5, sizeof(s_ram_store));
    memset(s_mock_flash_sector, 0xFF, sizeof(s_mock_flash_sector));
    s_mock_flash_inited = true;
    s_mock_fault_cfsr   = 0U;
    s_mock_fault_hfsr   = 0U;
    s_mock_fault_bfar   = 0U;
    s_mock_fault_mmfar  = 0U;
}

void blackbox_test_set_fault_regs(uint32_t cfsr, uint32_t hfsr, uint32_t bfar, uint32_t mmfar) {
    s_mock_fault_cfsr  = cfsr;
    s_mock_fault_hfsr  = hfsr;
    s_mock_fault_bfar  = bfar;
    s_mock_fault_mmfar = mmfar;
}
#endif

static uint32_t crc32_update(uint32_t crc, const uint8_t *data, size_t len) {
    /* 16-entry nibble lookup table (64 B .rodata): ~6x faster than bit-by-bit loop
     * while remaining bit-exact IEEE 802.3 CRC-32 (polynomial 0xEDB88320). */
    static const uint32_t k_crc32_nibble[16] = {
        0x00000000U, 0x1DB71064U, 0x3B6E20C8U, 0x26D930ACU,
        0x76DC4190U, 0x6B6B51F4U, 0x4DB26158U, 0x5005713CU,
        0xEDB88320U, 0xF00F9344U, 0xD6D6A3E8U, 0xCB61B38CU,
        0x9B64C2B0U, 0x86D3D2D4U, 0xA00AE278U, 0xBDBDF21CU,
    };
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        crc = (crc >> 4) ^ k_crc32_nibble[crc & 0x0FU];
        crc = (crc >> 4) ^ k_crc32_nibble[crc & 0x0FU];
    }
    return crc;
}

uint32_t blackbox_compute_crc(const blackbox_store_t *store) {
    if (store == NULL) {
        return 0U;
    }
    /* Hash header with crc32 field zeroed, then all ring entries */
    blackbox_header_t hdr_copy = store->hdr;
    hdr_copy.crc32             = 0U;

    uint32_t crc = 0xFFFFFFFFU;
    crc          = crc32_update(crc, (const uint8_t *)&hdr_copy, sizeof(hdr_copy));
    crc          = crc32_update(crc, (const uint8_t *)store->entries, sizeof(store->entries));
    return ~crc;
}

bool blackbox_validate_store(const blackbox_store_t *store) {
    if (store == NULL) {
        return false;
    }
    if (store->hdr.magic != BLACKBOX_MAGIC || store->hdr.version != BLACKBOX_VERSION) {
        return false;
    }
    if (store->hdr.write_idx >= BLACKBOX_MAX_ENTRIES || store->hdr.entry_count > BLACKBOX_MAX_ENTRIES) {
        return false;
    }
    return store->hdr.crc32 == blackbox_compute_crc(store);
}

static void blackbox_refresh_crc(void) {
    s_ram_store.hdr.crc32 = blackbox_compute_crc(&s_ram_store);
}

void blackbox_init(void) {
#ifdef BLACKBOX_HOST_TEST
    if (!s_mock_flash_inited) {
        memset(s_mock_flash_sector, 0xFF, sizeof(s_mock_flash_sector));
        s_mock_flash_inited = true;
    }
#endif

    if (blackbox_validate_store(&s_ram_store)) {
        /* Warm boot / soft reset / post-HardFault reset: preserve prior ring buffer! */
        s_ram_store.hdr.boot_count++;
        blackbox_refresh_crc();
    } else {
        /* Cold power-on boot (uninitialized SRAM): initialize clean header & ring buffer */
        memset(&s_ram_store, 0, sizeof(s_ram_store));
        s_ram_store.hdr.magic      = BLACKBOX_MAGIC;
        s_ram_store.hdr.version    = BLACKBOX_VERSION;
        s_ram_store.hdr.boot_count = 1U;
        blackbox_refresh_crc();
    }
}

void blackbox_log(blackbox_event_id_t event_id, uint8_t arg0, uint16_t arg1) {
    if (s_ram_store.hdr.magic != BLACKBOX_MAGIC) {
        blackbox_init();
    }

#ifndef BLACKBOX_HOST_TEST
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
#endif

    uint16_t idx = s_ram_store.hdr.write_idx;
    if (idx >= BLACKBOX_MAX_ENTRIES) {
        /* Guard against SRAM corruption causing out-of-bounds writes past 0x20007FFF */
        idx                         = 0U;
        s_ram_store.hdr.write_idx   = 0U;
        s_ram_store.hdr.entry_count = 0U;
    }
    s_ram_store.entries[idx].time_ms  = timer_read32();
    s_ram_store.entries[idx].event_id = (uint8_t)event_id;
    s_ram_store.entries[idx].arg0     = arg0;
    s_ram_store.entries[idx].arg1     = arg1;

    idx++;
    if (idx >= BLACKBOX_MAX_ENTRIES) {
        idx = 0U;
    }
    s_ram_store.hdr.write_idx = idx;
    if (s_ram_store.hdr.entry_count < BLACKBOX_MAX_ENTRIES) {
        s_ram_store.hdr.entry_count++;
    }
    s_ram_store.hdr.total_events++;
    uint32_t seq = s_ram_store.hdr.total_events;

#ifndef BLACKBOX_HOST_TEST
    __set_PRIMASK(primask);
#endif

    /* Recompute 1 KB CRC-32 with IRQs ENABLED so neither 64 us TMR1_OVF RGB scanning
     * nor 115200-baud USART2 RX (86.8 us/byte, 1-byte buffer) is ever stalled/overrun.
     * Commit only if no nested caller appended another event in the meantime. */
    uint32_t crc = blackbox_compute_crc(&s_ram_store);

#ifndef BLACKBOX_HOST_TEST
    primask = __get_PRIMASK();
    __disable_irq();
#endif
    if (s_ram_store.hdr.total_events == seq) {
        s_ram_store.hdr.crc32 = crc;
    }
#ifndef BLACKBOX_HOST_TEST
    __set_PRIMASK(primask);
#endif
}

void blackbox_clear_ram(void) {
#ifndef BLACKBOX_HOST_TEST
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
#endif

    uint32_t saved_boots = s_ram_store.hdr.boot_count;
    memset(&s_ram_store, 0, sizeof(s_ram_store));
    s_ram_store.hdr.magic      = BLACKBOX_MAGIC;
    s_ram_store.hdr.version    = BLACKBOX_VERSION;
    s_ram_store.hdr.boot_count = saved_boots;
    blackbox_refresh_crc();

#ifndef BLACKBOX_HOST_TEST
    __set_PRIMASK(primask);
#endif
}

/* ============================================================================
 * Bare-metal AT32F415RB Flash Sector 108 (0x0801B000, 1 KB) Persistence
 * Works safely both in normal runtime AND inside HardFault with IRQs disabled!
 * ============================================================================ */

#if !defined(BLACKBOX_HOST_TEST) && defined(__arm__)
#    ifndef FLASH_KEY1
#        define FLASH_KEY1 0x45670123U
#    endif
#    ifndef FLASH_KEY2
#        define FLASH_KEY2 0xCDEF89ABU
#    endif

static void at32_bb_flash_wait(void) {
    while ((FLASH->STS & FLASH_STS_OBF) != 0U) {
    }
}

static bool at32_bb_flash_erase_sector(void) {
    /* Hard safety guard: NEVER erase anything outside sector 108 (0x0801B000) */
    _Static_assert(BLACKBOX_FLASH_ADDR == 0x0801B000U, "Blackbox sector address mismatch");

    at32_bb_flash_wait();
    FLASH->UNLOCK = FLASH_KEY1;
    FLASH->UNLOCK = FLASH_KEY2;
    if ((FLASH->CTRL & FLASH_CTRL_OPLK) != 0U) {
        return false;
    }

    FLASH->STS  = 0x00000035U; /* Clear ODF, PRGMERR, EPPERR */
    FLASH->CTRL |= FLASH_CTRL_SECERS;
    FLASH->ADDR = BLACKBOX_FLASH_ADDR;
    FLASH->CTRL |= FLASH_CTRL_ERSTR;
    at32_bb_flash_wait();
    FLASH->CTRL &= ~FLASH_CTRL_SECERS;

    bool ok = ((FLASH->STS & (FLASH_STS_PRGMERR | FLASH_STS_EPPERR)) == 0U);
    FLASH->STS = 0x00000035U;
    FLASH->CTRL |= FLASH_CTRL_OPLK;
    return ok;
}

static bool at32_bb_flash_program_store(const blackbox_store_t *src) {
    at32_bb_flash_wait();
    FLASH->UNLOCK = FLASH_KEY1;
    FLASH->UNLOCK = FLASH_KEY2;
    if ((FLASH->CTRL & FLASH_CTRL_OPLK) != 0U) {
        return false;
    }

    FLASH->STS  = 0x00000035U;
    FLASH->CTRL |= FLASH_CTRL_FPRGM;

    const uint16_t   *in  = (const uint16_t *)src;
    volatile uint16_t *out = (volatile uint16_t *)(uintptr_t)BLACKBOX_FLASH_ADDR;
    const size_t      cnt = BLACKBOX_STORE_SIZE / sizeof(uint16_t);

    bool ok = true;
    for (size_t i = 0; i < cnt; ++i) {
        out[i] = in[i];
        at32_bb_flash_wait();
        if ((FLASH->STS & (FLASH_STS_PRGMERR | FLASH_STS_EPPERR)) != 0U || out[i] != in[i]) {
            ok = false;
            break;
        }
    }

    FLASH->CTRL &= ~FLASH_CTRL_FPRGM;
    FLASH->STS = 0x00000035U;
    FLASH->CTRL |= FLASH_CTRL_OPLK;
    return ok;
}
#endif

bool blackbox_erase_flash(void) {
#if defined(BLACKBOX_HOST_TEST) || !defined(__arm__)
    memset(s_mock_flash_sector, 0xFF, sizeof(s_mock_flash_sector));
    return true;
#else
    /* Turn off RGB row PMOS switches before single-bank Flash erase stalls CPU (~20 ms) */
    my9373_set_power(false);
    uint32_t primask = __get_PRIMASK();
    __disable_irq();
    bool ok = at32_bb_flash_erase_sector();
    __set_PRIMASK(primask);
    return ok;
#endif
}

static bool blackbox_save_to_flash_impl(bool in_fault_context) {
    if (s_ram_store.hdr.magic != BLACKBOX_MAGIC) {
        blackbox_init();
    }

#if defined(BLACKBOX_HOST_TEST) || !defined(__arm__)
    (void)in_fault_context;
    s_ram_store.hdr.flags |= BLACKBOX_FLAG_FLASH_SAVED;
    blackbox_refresh_crc();
    memset(s_mock_flash_sector, 0xFF, sizeof(s_mock_flash_sector));
    memcpy(s_mock_flash_sector, &s_ram_store, sizeof(s_ram_store));
    return true;
#else
    if (!in_fault_context) {
        /* Normal context: cleanly stop GPTD3/PWMD1/SPI1 via driver before Flash stall */
        my9373_set_power(false);
    }
    uint32_t primask = __get_PRIMASK();
    __disable_irq();

    s_ram_store.hdr.flags |= BLACKBOX_FLAG_FLASH_SAVED;
    blackbox_refresh_crc();

    bool ok = at32_bb_flash_erase_sector();
    if (ok) {
        ok = at32_bb_flash_program_store(&s_ram_store);
    }

    if (!in_fault_context) {
        __set_PRIMASK(primask);
    }
    return ok;
#endif
}

bool blackbox_save_to_flash(void) {
    return blackbox_save_to_flash_impl(false);
}

const blackbox_store_t *blackbox_get_ram_store(void) {
    return &s_ram_store;
}

const blackbox_store_t *blackbox_get_flash_store(void) {
#if defined(BLACKBOX_HOST_TEST) || !defined(__arm__)
    return (const blackbox_store_t *)(const void *)s_mock_flash_sector;
#else
    return (const blackbox_store_t *)(uintptr_t)BLACKBOX_FLASH_ADDR;
#endif
}

void blackbox_record_fault_and_save(blackbox_fault_t fault_type, const uint32_t *stacked_frame, uint32_t fault_sp) {
    if (s_ram_store.hdr.magic != BLACKBOX_MAGIC) {
        memset(&s_ram_store, 0, sizeof(s_ram_store));
        s_ram_store.hdr.magic   = BLACKBOX_MAGIC;
        s_ram_store.hdr.version = BLACKBOX_VERSION;
    }

    uint32_t lr  = 0U;
    uint32_t pc  = 0U;
    uint32_t psr = 0U;
    if (stacked_frame != NULL) {
#if !defined(BLACKBOX_HOST_TEST) && defined(__arm__)
        /* Validate stacked_frame lies within 32 KB AT32F415 SRAM before dereferencing:
         * on stack-overflow HardFaults, MSP/PSP can point below 0x20000000 and reading
         * stacked_frame[5..7] would cause a nested BusFault -> Cortex-M4 CPU LOCKUP! */
        uintptr_t addr = (uintptr_t)stacked_frame;
        if ((addr & 3U) == 0U && addr >= 0x20000000U && addr <= (0x20008000U - 32U)) {
            lr  = stacked_frame[5];
            pc  = stacked_frame[6];
            psr = stacked_frame[7];
        }
#else
        lr  = stacked_frame[5];
        pc  = stacked_frame[6];
        psr = stacked_frame[7];
#endif
    }

    s_ram_store.hdr.flags           |= BLACKBOX_FLAG_CRASH;
    s_ram_store.hdr.last_fault_type  = (uint32_t)fault_type;
    s_ram_store.hdr.fault_lr         = lr;
    s_ram_store.hdr.fault_pc         = pc;
    s_ram_store.hdr.fault_psr        = psr;
    s_ram_store.hdr.fault_sp         = fault_sp;

#if defined(BLACKBOX_HOST_TEST) || !defined(__arm__)
    s_ram_store.hdr.fault_cfsr  = s_mock_fault_cfsr;
    s_ram_store.hdr.fault_hfsr  = s_mock_fault_hfsr;
    s_ram_store.hdr.fault_bfar  = s_mock_fault_bfar;
    s_ram_store.hdr.fault_mmfar = s_mock_fault_mmfar;
#else
    s_ram_store.hdr.fault_cfsr  = SCB->CFSR;
    s_ram_store.hdr.fault_hfsr  = SCB->HFSR;
    s_ram_store.hdr.fault_bfar  = SCB->BFAR;
    s_ram_store.hdr.fault_mmfar = SCB->MMFAR;
#endif

    /* Append terminal fault event (without re-enabling IRQs; guard write_idx bounds) */
    uint16_t idx = s_ram_store.hdr.write_idx;
    if (idx >= BLACKBOX_MAX_ENTRIES) {
        idx                         = 0U;
        s_ram_store.hdr.write_idx   = 0U;
        s_ram_store.hdr.entry_count = 0U;
    }
    s_ram_store.entries[idx].time_ms  = timer_read32();
    s_ram_store.entries[idx].event_id = (uint8_t)BB_EVT_FAULT;
    s_ram_store.entries[idx].arg0     = (uint8_t)fault_type;
    s_ram_store.entries[idx].arg1     = (uint16_t)(pc & 0xFFFFU);
    idx                               = (uint16_t)((idx + 1U) % BLACKBOX_MAX_ENTRIES);
    s_ram_store.hdr.write_idx         = idx;
    if (s_ram_store.hdr.entry_count < BLACKBOX_MAX_ENTRIES) {
        s_ram_store.hdr.entry_count++;
    }
    s_ram_store.hdr.total_events++;

    (void)blackbox_save_to_flash_impl(true);
}

/* ============================================================================
 * Cortex-M4 Hardware Fault Vector Overrides (weak symbols in ChibiOS vectors.S)
 * Immediately cuts PB2 & RGB rows, captures exact CPU fault context into SRAM
 * + Flash sector 108, and triggers NVIC_SystemReset() for clean recovery.
 * ============================================================================ */
#if defined(__arm__) && !defined(BLACKBOX_HOST_TEST)
static void __attribute__((used, noreturn)) blackbox_fault_c(uint32_t *stacked_frame, uint32_t fault_type) {
    __disable_irq();
    /* Immediately halt TMR1 GCLK/scan engine (only if APB2 clock is enabled) & turn off PB2 +
     * all 5 active-high row PMOS switches via bare-metal registers (never call ChibiOS APIs!). */
    if ((CRM->APB2EN & CRM_APB2EN_TMR1EN) != 0U) {
        TMR1->IDEN  = 0U;
        TMR1->CTRL1 = 0U;
        TMR1->BRK   = 0U;
    }
    GPIOB->CLR = (1U << 2U) | (1U << 10U);
    GPIOC->CLR = (1U << 8U) | (1U << 7U) | (1U << 6U);
    GPIOF->CLR = (1U << 5U);

    blackbox_record_fault_and_save((blackbox_fault_t)fault_type, stacked_frame, (uint32_t)(uintptr_t)stacked_frame);
    NVIC_SystemReset();
    for (;;) {
    }
}

#define DEFINE_FAULT_TRAMPOLINE(name, fault_id)         \
    void __attribute__((naked)) name(void) {            \
        __asm volatile(                                 \
            "tst lr, #4          \n"                    \
            "ite eq              \n"                    \
            "mrseq r0, msp       \n"                    \
            "mrsne r0, psp       \n"                    \
            "movs r1, %0         \n"                    \
            "b blackbox_fault_c  \n"                    \
            :                                           \
            : "i"(fault_id)                             \
            : "r0", "r1");                              \
    }

DEFINE_FAULT_TRAMPOLINE(HardFault_Handler, BB_FAULT_HARDFAULT)
DEFINE_FAULT_TRAMPOLINE(MemManage_Handler, BB_FAULT_MEMMANAGE)
DEFINE_FAULT_TRAMPOLINE(BusFault_Handler, BB_FAULT_BUSFAULT)
DEFINE_FAULT_TRAMPOLINE(UsageFault_Handler, BB_FAULT_USAGEFAULT)
#endif

/* ============================================================================
 * Vendor Raw HID Handler (0xFB over existing VIA/Vial endpoint, 32-byte packets)
 * ============================================================================ */
static void put_le16(uint8_t *dst, uint16_t v) {
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void put_le32(uint8_t *dst, uint32_t v) {
    dst[0] = (uint8_t)(v & 0xFFU);
    dst[1] = (uint8_t)((v >> 8) & 0xFFU);
    dst[2] = (uint8_t)((v >> 16) & 0xFFU);
    dst[3] = (uint8_t)((v >> 24) & 0xFFU);
}

bool blackbox_handle_raw_hid(uint8_t *data, uint8_t length,
                             uint16_t bat_mv, uint8_t bt_state, uint8_t bt_channel, uint8_t usb_state) {
    if (data == NULL || length < 32U || data[0] != BLACKBOX_HID_CMD) {
        return false;
    }

    uint8_t sub  = data[1];
    uint8_t arg  = data[2];

    switch (sub) {
        case BLACKBOX_HID_SUB_INFO: {
            const blackbox_store_t *ram = blackbox_get_ram_store();
            const blackbox_store_t *fl  = blackbox_get_flash_store();
            bool fl_valid               = blackbox_validate_store(fl);

            memset(data + 2, 0, length - 2U);
            data[2] = 0x00U; /* status OK */
            data[3] = (uint8_t)BLACKBOX_VERSION;
            put_le32(data + 4, ram->hdr.boot_count);
            put_le16(data + 8, ram->hdr.entry_count);
            put_le32(data + 10, ram->hdr.total_events);
            data[14] = (uint8_t)(ram->hdr.flags & 0xFFU);
            data[15] = fl_valid ? (uint8_t)(0x80U | (fl->hdr.flags & 0x7FU)) : 0x00U;
            put_le32(data + 16, timer_read32());
            put_le16(data + 20, bat_mv);
            data[22] = bt_state;
            data[23] = bt_channel;
            data[24] = usb_state;
            data[25] = (uint8_t)BLACKBOX_HID_PAGE_COUNT;
            put_le16(data + 26, (uint16_t)BLACKBOX_STORE_SIZE);
            put_le32(data + 28, fl_valid ? fl->hdr.last_fault_type : 0U);
            return true;
        }
        case BLACKBOX_HID_SUB_READ_RAM:
        case BLACKBOX_HID_SUB_READ_FL: {
            uint8_t page = arg;
            memset(data + 4, 0, length - 4U);
            if (page >= BLACKBOX_HID_PAGE_COUNT) {
                data[3] = 0xFFU; /* out of range */
                return true;
            }
            const uint8_t *src = (const uint8_t *)((sub == BLACKBOX_HID_SUB_READ_RAM)
                                                       ? blackbox_get_ram_store()
                                                       : blackbox_get_flash_store());
            size_t off         = (size_t)page * BLACKBOX_HID_CHUNK_BYTES;
            size_t rem         = BLACKBOX_STORE_SIZE - off;
            size_t chunk       = rem < BLACKBOX_HID_CHUNK_BYTES ? rem : BLACKBOX_HID_CHUNK_BYTES;
            data[2]            = page;
            data[3]            = (uint8_t)chunk;
            memcpy(data + 4, src + off, chunk);
            return true;
        }
        case BLACKBOX_HID_SUB_SNAPSHOT: {
            blackbox_log(BB_EVT_SNAPSHOT, 1U, 0U);
            bool ok = blackbox_save_to_flash();
            memset(data + 2, 0, length - 2U);
            data[2] = ok ? 0x00U : 0x01U;
            return true;
        }
        case BLACKBOX_HID_SUB_CLR_RAM: {
            blackbox_clear_ram();
            memset(data + 2, 0, length - 2U);
            data[2] = 0x00U;
            return true;
        }
        case BLACKBOX_HID_SUB_CLR_FL: {
            bool ok = blackbox_erase_flash();
            memset(data + 2, 0, length - 2U);
            data[2] = ok ? 0x00U : 0x01U;
            return true;
        }
        default:
            return false;
    }
}
