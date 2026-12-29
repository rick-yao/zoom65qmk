// Copyright 2026 Zoom65 V2 Open Firmware Contributors
// SPDX-License-Identifier: GPL-2.0-or-later
//
// RGB-safe AT32F415RB Embedded Flash (EFLD1) backing store for QMK Wear-Leveling EEPROM.
//
// Why custom instead of stock wear_leveling_efl.c:
//   AT32F415RB is a single-bank Flash MCU: every sector erase (~20 ms x 8 sectors = ~160 ms
//   during compaction) and halfword program stalls all Flash instruction fetches — including
//   the 15.625 kHz TMR1_OVF RGB row-scan ISR. Without cutting PB2 / stopping TMR1 first, one
//   high-side row PMOS stays stuck ON at 100% duty (5x peak current), causing bright flashes
//   and LiPo brown-out risk during Flash writes.
//
//   backing_store_unlock() cleanly powers down MY9373 via my9373_set_power(false) before
//   unlocking EFLD1; housekeeping_task_kb() automatically restores RGB power on the very next
//   main-loop tick whenever RGB is enabled and safe.
//
//   Strict sector bounds guard guarantees sectors 110..117 (0x0801B800..0x0801D7FF) NEVER
//   touch firmware (<=0x0801AFFF), blackbox (0x0801B000), or factory UID (0x0801E400+).

#include <stdbool.h>
#include <hal.h>
#include "wear_leveling.h"
#include "wear_leveling_internal.h"
#include "my9373_rgb.h"

#define ZOOM65_EFL_FIRST_SECTOR 110U
#define ZOOM65_EFL_SECTOR_COUNT 8U
#define ZOOM65_EFL_SECTOR_SIZE  1024U
#define ZOOM65_EFL_MAX_OFFSET   ((ZOOM65_EFL_FIRST_SECTOR + ZOOM65_EFL_SECTOR_COUNT) * ZOOM65_EFL_SECTOR_SIZE)

STATIC_ASSERT(WEAR_LEVELING_EFL_FIRST_SECTOR == ZOOM65_EFL_FIRST_SECTOR,
              "EEPROM must start at sector 110 (0x0801B800)");
STATIC_ASSERT(WEAR_LEVELING_BACKING_SIZE == (ZOOM65_EFL_SECTOR_COUNT * ZOOM65_EFL_SECTOR_SIZE),
              "EEPROM backing store must be 8 KB (sectors 110..117, strictly below 0x0801E400)");
STATIC_ASSERT(BACKING_STORE_WRITE_SIZE == 2,
              "AT32F415 Flash line write size must be 2 bytes (halfword)");

static flash_offset_t s_base_offset         = UINT32_MAX;
static flash_sector_t s_first_sector        = ZOOM65_EFL_FIRST_SECTOR;
static flash_sector_t s_sector_count        = 0U;
static BaseFlash     *s_flash               = NULL;
static bool           s_flash_erased_is_one = true;
static volatile bool  s_is_issuing_read     = false;
static volatile bool  s_ecc_error_occurred  = false;

bool backing_store_init(void) {
    s_flash = (BaseFlash *)&EFLD1;

    /* Re-lock EFL in case bootloader left Flash unlocked */
    backing_store_lock();

    const flash_descriptor_t *desc = flashGetDescriptor(s_flash);
    s_flash_erased_is_one          = (desc->attributes & FLASH_ATTR_ERASED_IS_ONE) != 0U;

    uint32_t counter = 0U;
    s_sector_count   = 0U;
    for (flash_sector_t i = 0U; (s_first_sector + i) < desc->sectors_count; ++i) {
        counter += flashGetSectorSize(s_flash, s_first_sector + i);
        if (counter >= WEAR_LEVELING_BACKING_SIZE) {
            s_sector_count = (flash_sector_t)(i + 1U);
            s_base_offset  = flashGetSectorOffset(s_flash, s_first_sector);
            break;
        }
    }

    if (s_sector_count == 0U || s_base_offset == UINT32_MAX ||
        (s_base_offset + WEAR_LEVELING_BACKING_SIZE) > ZOOM65_EFL_MAX_OFFSET) {
        chSysHalt("Invalid Zoom65 EFL wear-leveling sector layout");
    }

    return true;
}

bool backing_store_unlock(void) {
    /* Halt TMR1_OVF RGB scan & cut PB2 before single-bank Flash erase/program stalls CPU */
    my9373_set_power(false);
    return eflStart(&EFLD1, NULL) == HAL_RET_SUCCESS;
}

bool backing_store_erase(void) {
    bool ret = true;
    for (flash_sector_t i = 0U; i < s_sector_count; ++i) {
        flash_sector_t sec = (flash_sector_t)(s_first_sector + i);
        if (sec < ZOOM65_EFL_FIRST_SECTOR || sec >= (ZOOM65_EFL_FIRST_SECTOR + ZOOM65_EFL_SECTOR_COUNT)) {
            return false;
        }
        flash_error_t status = flashStartEraseSector(s_flash, sec);
        if (status != FLASH_NO_ERROR && status != FLASH_BUSY_ERASING) {
            ret = false;
        }
        status = flashWaitErase(s_flash);
        if (status != FLASH_NO_ERROR && status != FLASH_BUSY_ERASING) {
            ret = false;
        }
    }
    return ret;
}

bool backing_store_write(uint32_t address, backing_store_int_t value) {
    if (address > (WEAR_LEVELING_BACKING_SIZE - sizeof(value))) {
        return false;
    }
    uint32_t offset = s_base_offset + address;
    if ((offset + sizeof(value)) > ZOOM65_EFL_MAX_OFFSET) {
        return false;
    }
    if (s_flash_erased_is_one) {
        value = (backing_store_int_t)(~value);
    }
    return flashProgram(s_flash, offset, sizeof(value), (const uint8_t *)&value) == FLASH_NO_ERROR;
}

bool backing_store_lock(void) {
    eflStop(&EFLD1);
    return true;
}

bool backing_store_read(uint32_t address, backing_store_int_t *value) {
    if (value == NULL || address > (WEAR_LEVELING_BACKING_SIZE - sizeof(*value))) {
        return false;
    }
    uint32_t             offset = s_base_offset + address;
    backing_store_int_t *loc    = (backing_store_int_t *)flashGetOffsetAddress(s_flash, offset);

    s_is_issuing_read    = true;
    s_ecc_error_occurred = false;
    backing_store_int_t tmp = s_flash_erased_is_one ? (backing_store_int_t)(~(*loc)) : (*loc);
    s_is_issuing_read    = false;

    if (s_ecc_error_occurred) {
        s_ecc_error_occurred = false;
        *value               = 0U;
        return false;
    }

    *value = tmp;
    return true;
}

bool backing_store_allow_ecc_errors(void) {
    return s_is_issuing_read;
}

void backing_store_signal_ecc_error(void) {
    s_ecc_error_occurred = true;
}
