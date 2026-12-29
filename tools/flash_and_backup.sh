#!/usr/bin/env bash
set -euo pipefail

# Safe DFU backup & flash helper for Meletrix Zoom65 V2 Wireless RGB (AT32F415RBT7, 128 KB Flash)
# CRITICAL SAFETY RULE:
#   - NEVER perform full-chip erase! Factory UID license blob lives at 0x0801E400.
#   - ALWAYS back up the full 128 KB Flash (0x08000000..0x0801FFFF) before first flash.
#   - Firmware MUST fit below 0x0801B000 (108 KB max) to preserve Blackbox, EEPROM, and UID.

DFU_VIDPID="2e3c:df11"
FLASH_BASE="0x08000000"
FLASH_FULL_SIZE="0x20000" # 128 KB (AT32F415RBT7: 128 * 1 KB sectors)
MAX_FW_BYTES=$((0x1B000)) # 110,592 bytes (stop strictly before 0x0801B000 Blackbox/EEPROM/UID)

usage() {
    cat <<EOF
Usage: $0 <command> [file]

Commands:
  check                 Verify AT32 ROM DFU device (2e3c:df11) is connected
  backup <out.bin>      Dump FULL 128 KB Flash (0x08000000..0x0801FFFF) including 0x0801E400 license area
  flash <firmware.bin>  Verify firmware size <= 108 KB and flash safely to 0x08000000 (NO mass erase)
  restore <backup.bin>  Restore a full 128 KB Flash backup (0x08000000..0x0801FFFF)
EOF
}

require_dfu_util() {
    if ! command -v dfu-util >/dev/null 2>&1; then
        echo "ERROR: dfu-util not found. Install with: brew install dfu-util" >&2
        exit 1
    fi
}

check_device() {
    require_dfu_util
    echo "Checking for AT32 ROM USB DFU device ($DFU_VIDPID)..."
    dfu-util -l | grep -i "2e3c:df11" || {
        echo "No AT32 DFU device (2e3c:df11) detected." >&2
        echo "Enter DFU via: hold B while plugging USB, or VIA 0x0B bootloader jump, or hardware BOOT0." >&2
        exit 1
    }
}

cmd="${1:-}"
case "$cmd" in
    check)
        check_device
        ;;
    backup)
        out="${2:-zoom65v2_factory_128k.bin}"
        if [[ -e "$out" ]]; then
            echo "ERROR: $out already exists. Refusing to overwrite existing backup." >&2
            exit 1
        fi
        check_device
        echo "Dumping full 128 KB Flash ($FLASH_BASE, size $FLASH_FULL_SIZE) to $out..."
        dfu-util -d "$DFU_VIDPID" -a 0 -s "${FLASH_BASE}:${FLASH_FULL_SIZE}" -U "$out"
        actual_size=$(wc -c < "$out" | tr -d ' ')
        echo "Backup complete: $out ($actual_size bytes)"
        if [[ "$actual_size" -ne 131072 ]]; then
            echo "WARNING: Expected 131072 bytes (128 KB), got $actual_size bytes!" >&2
            exit 1
        fi
        # Verify non-blank factory region around 0x1E400 and valid ARM vector table
        python3 - "$out" << 'PY'
import struct, sys
data = open(sys.argv[1], "rb").read()
msp, reset = struct.unpack_from("<II", data, 0)
if not (0x20000000 < msp <= 0x20008000 and (msp % 8) == 0 and (reset & 1) == 1 and 0x08000000 <= (reset & ~1) < 0x08020000):
    print(f"ERROR: Backup vector table looks invalid (MSP=0x{msp:08X}, Reset=0x{reset:08X})!", file=sys.stderr)
    sys.exit(1)
lic = data[0x1E400:0x1E500]
non_ff = sum(1 for b in lic if b != 0xFF)
non_00 = sum(1 for b in lic if b != 0x00)
if non_ff == 0 or non_00 == 0:
    print(f"ERROR: Factory region 0x0801E400..0x0801E500 appears blank (non_ff={non_ff}, non_00={non_00})!", file=sys.stderr)
    sys.exit(1)
print(f"Backup verified: MSP=0x{msp:08X}, Reset=0x{reset:08X}, factory region 0x0801E400 has {non_ff}/256 non-0xFF bytes.")
PY
        ;;
    flash)
        fw="${2:-}"
        if [[ -z "$fw" || ! -f "$fw" ]]; then
            echo "ERROR: Please provide an existing .bin firmware file." >&2
            usage
            exit 1
        fi
        fw_size=$(wc -c < "$fw" | tr -d ' ')
        if [[ "$fw_size" -le 512 ]]; then
            echo "ERROR: Firmware $fw is suspiciously small ($fw_size bytes)." >&2
            exit 1
        fi
        if [[ "$fw_size" -gt "$MAX_FW_BYTES" ]]; then
            echo "ERROR: Firmware $fw ($fw_size bytes) exceeds safe limit $MAX_FW_BYTES (0x1B000 = 108 KB)!" >&2
            echo "Refusing to flash to protect Blackbox (0x0801B000), EEPROM (0x0801B800), and UID (0x0801E400)." >&2
            exit 1
        fi
        # Validate ARM Cortex-M4 vector table (MSP in 32 KB SRAM, Reset_Handler Thumb in < 108 KB Flash)
        python3 - "$fw" << 'PY'
import struct, sys
data = open(sys.argv[1], "rb").read(8)
msp, reset = struct.unpack("<II", data)
if not (0x20000000 < msp <= 0x20008000 and (msp % 8) == 0):
    print(f"ERROR: Invalid firmware MSP 0x{msp:08X} (expected 8-byte aligned in 32 KB SRAM).", file=sys.stderr)
    sys.exit(1)
if not ((reset & 1) == 1 and 0x08000000 <= (reset & ~1) < 0x0801B000):
    print(f"ERROR: Invalid firmware Reset_Handler 0x{reset:08X} (expected Thumb in 0x08000000..0x0801AFFF).", file=sys.stderr)
    sys.exit(1)
print(f"Firmware vector table OK: MSP=0x{msp:08X}, Reset=0x{reset:08X}")
PY
        check_device
        echo "Flashing $fw ($fw_size bytes <= $MAX_FW_BYTES limit) to $FLASH_BASE (page-only erase, leaving 0x0801B000+ intact)..."
        dfu-util -d "$DFU_VIDPID" -a 0 -s "${FLASH_BASE}:leave" -D "$fw"
        echo "Flash complete!"
        ;;
    restore)
        bak="${2:-}"
        if [[ -z "$bak" || ! -f "$bak" ]]; then
            echo "ERROR: Please provide an existing 128 KB backup .bin file." >&2
            exit 1
        fi
        bak_size=$(wc -c < "$bak" | tr -d ' ')
        if [[ "$bak_size" -ne 131072 ]]; then
            echo "ERROR: Expected 131072-byte full 128 KB backup, got $bak_size bytes." >&2
            exit 1
        fi
        # Validate ARM vector table & non-blank factory UID region before overwriting full 128 KB Flash!
        python3 - "$bak" << 'PY'
import struct, sys
data = open(sys.argv[1], "rb").read()
msp, reset = struct.unpack_from("<II", data, 0)
if not (0x20000000 < msp <= 0x20008000 and (msp % 8) == 0):
    print(f"ERROR: Refusing restore — invalid MSP 0x{msp:08X} in backup file!", file=sys.stderr)
    sys.exit(1)
if not ((reset & 1) == 1 and 0x08000000 <= (reset & ~1) < 0x08020000):
    print(f"ERROR: Refusing restore — invalid Reset_Handler 0x{reset:08X} in backup file!", file=sys.stderr)
    sys.exit(1)
lic = data[0x1E400:0x1E500]
non_ff = sum(1 for b in lic if b != 0xFF)
non_00 = sum(1 for b in lic if b != 0x00)
if non_ff == 0 or non_00 == 0:
    print(f"ERROR: Refusing restore — factory UID region 0x0801E400..0x0801E500 is blank (non_ff={non_ff}, non_00={non_00})!", file=sys.stderr)
    sys.exit(1)
print(f"Restore image verified: MSP=0x{msp:08X}, Reset=0x{reset:08X}, UID region has {non_ff}/256 non-0xFF bytes.")
PY
        check_device
        echo "Restoring full 128 KB Flash backup from $bak..."
        dfu-util -d "$DFU_VIDPID" -a 0 -s "${FLASH_BASE}:leave" -D "$bak"
        echo "Restore complete!"
        ;;
    *)
        usage
        exit 1
        ;;
esac
