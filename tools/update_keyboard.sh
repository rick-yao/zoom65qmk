#!/usr/bin/env bash
set -euo pipefail

# One-command firmware updater + Vial profile restorer for Zoom65 V2 Wireless RGB.
#
# When the keyboard is already unlocked in Vial (Esc + Enter) or already in AT32 ROM DFU (2e3c:df11):
#   1. Optionally rebuilds & verifies the latest firmware (--build, or if build/*.bin is missing)
#   2. Jumps to AT32 ROM DFU via VIA 0x0B (unless already in DFU)
#   3. Safely flashes the <=108 KB firmware (preserving Blackbox, EEPROM, and 0x0801E400 UID)
#   4. Waits for USB HID re-enumeration and verifies telemetry (flash_fault=0)
#   5. Restores and readback-verifies your .vil profile (keymaps, encoders, QSID 21, layout_options)

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." && pwd)"

FW_BIN="${REPO_ROOT}/build/meletrix_zoom65_v2_wireless_vial.bin"
PROFILE_PATH=""
NO_PROFILE=0
DO_BUILD=0

usage() {
    cat <<EOF
Usage: $0 [options] [profile.vil]

Options:
  --build                Rebuild & verify firmware (make build verify tools) before flashing
  --firmware <fw.bin>    Firmware .bin path (default: build/meletrix_zoom65_v2_wireless_vial.bin)
  --profile <file.vil>   Vial .vil profile to restore after flashing
  --no-profile           Flash firmware only; do not load a .vil profile
  -h, --help             Show this help

Default profile resolution (when neither --profile, positional .vil, nor --no-profile is given):
  Uses profiles/rick_personal.vil if present, otherwise uses the sole profiles/*.vil file if unique.
EOF
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --build)
            DO_BUILD=1
            shift
            ;;
        --firmware)
            if [[ $# -lt 2 ]]; then
                echo "ERROR: --firmware requires a file path." >&2
                exit 1
            fi
            FW_BIN="$2"
            shift 2
            ;;
        --profile)
            if [[ $# -lt 2 ]]; then
                echo "ERROR: --profile requires a file path." >&2
                exit 1
            fi
            PROFILE_PATH="$2"
            shift 2
            ;;
        --no-profile)
            NO_PROFILE=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        -*)
            echo "ERROR: Unknown option: $1" >&2
            usage >&2
            exit 1
            ;;
        *)
            if [[ -n "$PROFILE_PATH" ]]; then
                echo "ERROR: Unexpected extra argument: $1" >&2
                usage >&2
                exit 1
            fi
            PROFILE_PATH="$1"
            shift
            ;;
    esac
done

# Resolve default profile unless --no-profile
if [[ "$NO_PROFILE" -eq 0 && -z "$PROFILE_PATH" ]]; then
    if [[ -f "${REPO_ROOT}/profiles/rick_personal.vil" ]]; then
        PROFILE_PATH="${REPO_ROOT}/profiles/rick_personal.vil"
    else
        shopt -s nullglob
        vils=("${REPO_ROOT}"/profiles/*.vil)
        shopt -u nullglob
        if [[ "${#vils[@]}" -eq 1 ]]; then
            PROFILE_PATH="${vils[0]}"
        fi
    fi
fi

if [[ "$NO_PROFILE" -eq 0 && -n "$PROFILE_PATH" && ! -f "$PROFILE_PATH" ]]; then
    echo "ERROR: Profile file not found: $PROFILE_PATH" >&2
    exit 1
fi

HID_BIN="${REPO_ROOT}/tools/zoom65_blackbox_hid"
FLASH_SCRIPT="${REPO_ROOT}/tools/flash_and_backup.sh"
PYTHON_BIN="${REPO_ROOT}/.venv/bin/python3"
if [[ ! -x "$PYTHON_BIN" ]]; then
    PYTHON_BIN="python3"
fi

if ! command -v dfu-util >/dev/null 2>&1; then
    echo "ERROR: dfu-util not found. Install with: brew install dfu-util" >&2
    exit 1
fi

# 1. Build firmware / tools if requested or missing
if [[ "$DO_BUILD" -eq 1 || ! -f "$FW_BIN" ]]; then
    echo "[1/5] Building and verifying latest firmware..."
    make -C "$REPO_ROOT" build verify tools
elif [[ ! -x "$HID_BIN" ]]; then
    echo "[1/5] Building macOS Raw HID helper tool..."
    make -C "$REPO_ROOT" tools
else
    echo "[1/5] Using existing firmware: $FW_BIN"
fi

if [[ ! -f "$FW_BIN" ]]; then
    echo "ERROR: Firmware file not found: $FW_BIN" >&2
    exit 1
fi

is_dfu_connected() {
    dfu-util -l 2>/dev/null | grep -qi "2e3c:df11"
}

# 2. Enter AT32 ROM DFU mode (if not already in DFU)
if is_dfu_connected; then
    echo "[2/5] Keyboard is already in AT32 ROM DFU mode (2e3c:df11)."
else
    echo "[2/5] Checking Vial unlock status on connected keyboard..."
    if ! unlock_resp=$(printf "FE05\n" | "$HID_BIN" raw-batch 2>/dev/null); then
        echo "ERROR: Could not communicate with Zoom65 V2 Raw HID (1EA7:CCBB)." >&2
        echo "       Make sure the keyboard is connected over USB, or enter DFU manually (hold Fn+RShift+R 3s)." >&2
        exit 1
    fi
    unlock_byte="${unlock_resp:0:2}"
    if [[ "$unlock_byte" != "01" ]]; then
        echo "ERROR: Keyboard is currently LOCKED in Vial (unlock status=0x${unlock_byte})." >&2
        echo "       Please unlock in Vial (hold Esc + Enter) OR hold Fn+RShift+R for 3s to enter DFU, then re-run." >&2
        exit 1
    fi

    echo "      Vial is unlocked -> sending VIA 0x0B bootloader jump..."
    printf "0B\n" | "$HID_BIN" raw-batch >/dev/null 2>&1 || true

    dfu_ready=0
    for _ in $(seq 1 20); do
        sleep 0.5
        if is_dfu_connected; then
            dfu_ready=1
            break
        fi
    done
    if [[ "$dfu_ready" -ne 1 ]]; then
        echo "ERROR: Timed out waiting for AT32 ROM DFU device (2e3c:df11)." >&2
        exit 1
    fi
    echo "      AT32 ROM DFU (2e3c:df11) detected."
fi

# 3. Flash firmware safely (handle AT32 fast-reset exit code 74 on :leave cleanly)
echo "[3/5] Flashing $FW_BIN (page-only erase, UID 0x0801E400 protected)..."
flash_log="$(mktemp)"
trap 'rm -f "$flash_log"' EXIT

set +e
"$FLASH_SCRIPT" flash "$FW_BIN" 2>&1 | tee "$flash_log"
flash_rc="${PIPESTATUS[0]}"
set -e

if [[ "$flash_rc" -ne 0 ]]; then
    if [[ "$flash_rc" -eq 74 ]] && grep -q "File downloaded successfully" "$flash_log"; then
        echo "      (Note: AT32 reset immediately on DFU leave — download verified 100% complete.)"
    else
        echo "ERROR: Flashing failed (exit code $flash_rc)." >&2
        exit "$flash_rc"
    fi
fi

# 4. Wait for USB HID re-enumeration & check telemetry
echo "[4/5] Waiting for keyboard to reboot into USB HID..."
hid_ready=0
info_out=""
for _ in $(seq 1 20); do
    sleep 0.5
    if info_out=$("$HID_BIN" info 2>/dev/null); then
        hid_ready=1
        break
    fi
done

if [[ "$hid_ready" -ne 1 ]]; then
    echo "ERROR: Timed out waiting for keyboard USB Raw HID after flashing." >&2
    exit 1
fi
echo "$info_out"

if echo "$info_out" | grep -q "flash_fault=[1-9]"; then
    echo "WARNING: Non-zero flash_fault reported in blackbox!" >&2
fi

# 5. Restore Vial .vil profile if configured
if [[ "$NO_PROFILE" -eq 0 && -n "$PROFILE_PATH" ]]; then
    echo "[5/5] Restoring Vial profile: $PROFILE_PATH"
    "$PYTHON_BIN" "${REPO_ROOT}/tools/load_vial_profile.py" "$PROFILE_PATH"
else
    echo "[5/5] Skipping Vial profile restore (--no-profile or no default profile found)."
fi

qsid21_resp=$(printf "FE0A1500\n" | "$HID_BIN" raw-batch 2>/dev/null || true)
if [[ -n "$qsid21_resp" ]]; then
    echo "Done! Current QSID 21 (Magic/OS/NKRO) raw reply: ${qsid21_resp:0:10}"
else
    echo "Done!"
fi
