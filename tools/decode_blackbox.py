#!/usr/bin/env python3
"""
Zoom65 V2 Wireless RGB Blackbox Flight Recorder & Crash Dump Decoder.

Decodes 1,024-byte blackbox dumps captured either:
  - Live over USB Raw HID via tools/zoom65_blackbox_hid (0xFB)
  - Offline via DFU: dfu-util -d 2e3c:df11 -a 0 -s 0x0801B000:0x400 -U crash.bin

Optionally symbolizes fault_pc / fault_lr against build/meletrix_zoom65_v2_wireless_vial.elf
using arm-none-eabi-addr2line.
"""

from __future__ import annotations

import argparse
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib
from pathlib import Path

BLACKBOX_MAGIC = 0x5A363542
BLACKBOX_VERSION = 1
BLACKBOX_MAX_ENTRIES = 120
BLACKBOX_STORE_SIZE = 1024

FAULT_NAMES = {
    0: "NONE",
    1: "HardFault",
    2: "MemManage",
    3: "BusFault",
    4: "UsageFault",
    5: "Panic/Assert",
}

EVENT_NAMES = {
    0x00: "NONE",
    0x01: "BOOT",
    0x02: "USB_STATE",
    0x03: "HOST_SWITCH",
    0x04: "BT_INIT_STEP",
    0x05: "BT_STATE",
    0x06: "BT_EVENT_HEX",
    0x07: "BT_CMD",
    0x08: "BAT_SAMPLE",
    0x09: "BAT_LOW_CUTOFF",
    0x0A: "RGB_POWER",
    0x0B: "OS_MODE",
    0x0C: "DFU_JUMP",
    0x0D: "SNAPSHOT",
    0x0E: "FAULT",
    0x0F: "BT_RX_UNKNOWN",
}

BT_STATES = {0: "IDLE", 1: "PAIRING", 2: "CONNECTED", 3: "DISCONNECTED", 4: "SLEEP"}
BT_CMDS = {1: "CONNECT", 2: "PAIR", 3: "DISCONN", 4: "DEEPSLEEP", 5: "WAKE", 6: "REINIT", 7: "HID_TX"}
USB_STATES = {0: "UNINIT", 1: "STOP", 2: "READY", 3: "SELECTED", 4: "ACTIVE", 5: "SUSPENDED"}
HOSTS = {0: "AUTO", 1: "NONE", 2: "USB", 3: "BLUETOOTH", 4: "2.4G"}


def symbolize(addr: int, elf_path: Path | None) -> str:
    if addr == 0 or elf_path is None or not elf_path.is_file():
        return ""
    repo_root = Path(__file__).resolve().parent.parent
    tool = repo_root / ".toolchain" / "bin" / "arm-none-eabi-addr2line"
    if not tool.is_file():
        found = shutil.which("arm-none-eabi-addr2line")
        if not found:
            return ""
        tool = Path(found)
    try:
        out = subprocess.check_output(
            [str(tool), "-f", "-i", "-e", str(elf_path), hex(addr & ~1)],
            text=True,
            stderr=subprocess.DEVNULL,
        ).strip()
        return " -> " + " @ ".join(out.splitlines())
    except Exception:
        return ""


def format_event(ev_id: int, arg0: int, arg1: int) -> str:
    name = EVENT_NAMES.get(ev_id, f"UNKNOWN(0x{ev_id:02X})")
    if ev_id == 0x01:
        return f"{name:15s} vbus={(arg0 >> 1) & 1} usb_enum={arg0 & 1} boot#{arg1}"
    if ev_id == 0x02:
        return f"{name:15s} usb={USB_STATES.get(arg0, str(arg0))} vbus={arg1}"
    if ev_id == 0x03:
        return f"{name:15s} desired={HOSTS.get(arg0, str(arg0))} active={HOSTS.get(arg1, str(arg1))}"
    if ev_id == 0x04:
        return f"{name:15s} step={arg0} bt_state={BT_STATES.get(arg1, str(arg1))}"
    if ev_id == 0x05:
        return f"{name:15s} state={BT_STATES.get(arg0, str(arg0))} ch={arg1}"
    if ev_id == 0x06:
        if arg1 == 0xEEEE:
            return f"{name:15s} state={BT_STATES.get(arg0, str(arg0))} RX=ERROR"
        return f"{name:15s} state={BT_STATES.get(arg0, str(arg0))} +EVENT:0x{arg1:04X}"
    if ev_id == 0x07:
        if arg0 == 7:
            return f"{name:15s} cmd=HID_TX mods=0x{(arg1 >> 8) & 0xFF:02X} key0=0x{arg1 & 0xFF:02X}"
        return f"{name:15s} cmd={BT_CMDS.get(arg0, str(arg0))} ch={arg1}"
    if ev_id == 0x08:
        return f"{name:15s} level={arg0 & 0x7F}/10 chrg={(arg0 >> 7) & 1} vbat={arg1}mV"
    if ev_id == 0x09:
        return f"{name:15s} {'CUTOFF' if arg0 else 'RECOVER'} vbat={arg1}mV"
    if ev_id == 0x0A:
        return f"{name:15s} {'ON' if arg0 else 'OFF'} reason_mask=0x{arg1:X}"
    if ev_id == 0x0B:
        return f"{name:15s} {'Mac' if arg0 else 'Win'}"
    if ev_id == 0x0C:
        return f"{name:15s} {'ALLOWED' if arg0 else 'BLOCKED_NO_USB'} vbus={arg1}"
    if ev_id == 0x0E:
        return f"{name:15s} type={FAULT_NAMES.get(arg0, str(arg0))} pc_lo=0x{arg1:04X}"
    if ev_id == 0x0F:
        b0, b1 = (arg1 >> 8) & 0xFF, arg1 & 0xFF
        c0 = chr(b0) if 32 <= b0 < 127 else "."
        c1 = chr(b1) if 32 <= b1 < 127 else "."
        return f"{name:15s} state={BT_STATES.get(arg0, str(arg0))} raw=0x{arg1:04X} ('{c0}{c1}')"
    return f"{name:15s} arg0={arg0} arg1=0x{arg1:04X}"


def decode_bytes(raw: bytes, elf_path: Path | None) -> int:
    if len(raw) < BLACKBOX_STORE_SIZE:
        print(f"ERROR: Dump too short ({len(raw)} bytes, need {BLACKBOX_STORE_SIZE})", file=sys.stderr)
        return 1
    if len(raw) > BLACKBOX_STORE_SIZE:
        print(f"WARNING: Dump larger than {BLACKBOX_STORE_SIZE} bytes ({len(raw)}), decoding first {BLACKBOX_STORE_SIZE} bytes.", file=sys.stderr)
    raw = raw[:BLACKBOX_STORE_SIZE]

    fields = struct.unpack_from("<IHHIIHHIIIIIIIIIII", raw, 0)
    (
        magic, version, flags, boot_count, total_events, write_idx, entry_count,
        last_fault, fault_pc, fault_lr, fault_psr, fault_cfsr, fault_hfsr,
        fault_bfar, fault_mmfar, fault_sp, stored_crc, _r0,
    ) = fields

    if all(b == 0xFF for b in raw):
        print("Blackbox store is ERASED (all 0xFF) — no crash or snapshot stored.")
        return 0

    # Recompute CRC with crc32 field zeroed (offset 56..60)
    zeroed = raw[:56] + b"\x00\x00\x00\x00" + raw[60:]
    calc_crc = zlib.crc32(zeroed) & 0xFFFFFFFF

    print("=== Zoom65 V2 Wireless RGB Blackbox Report ===")
    print(f"Magic:        0x{magic:08X} ({'OK' if magic == BLACKBOX_MAGIC else 'INVALID'})")
    print(f"Version:      {version}  | Flags: 0x{flags:04X} (crash={bool(flags & 1)}, flash_saved={bool(flags & 2)})")
    print(f"CRC-32:       stored=0x{stored_crc:08X} calc=0x{calc_crc:08X} ({'VALID' if stored_crc == calc_crc else 'MISMATCH!'})")
    print(f"Boot count:   {boot_count} | Total events: {total_events} | Stored: {entry_count}/{BLACKBOX_MAX_ENTRIES} (cursor={write_idx})")

    if last_fault != 0 or (flags & 1):
        print("\n--- CRASH CONTEXT ---")
        print(f"Fault Type:   {FAULT_NAMES.get(last_fault, str(last_fault))}")
        print(f"Fault PC:     0x{fault_pc:08X}{symbolize(fault_pc, elf_path)}")
        print(f"Fault LR:     0x{fault_lr:08X}{symbolize(fault_lr, elf_path)}")
        print(f"Fault xPSR:   0x{fault_psr:08X}  | SP: 0x{fault_sp:08X}")
        print(f"CFSR:         0x{fault_cfsr:08X}  | HFSR: 0x{fault_hfsr:08X}")
        print(f"BFAR:         0x{fault_bfar:08X}  | MMFAR: 0x{fault_mmfar:08X}")

    if entry_count > 0 and entry_count <= BLACKBOX_MAX_ENTRIES and write_idx < BLACKBOX_MAX_ENTRIES:
        print(f"\n--- FLIGHT RECORDER ({entry_count} events, oldest -> newest) ---")
        start = (write_idx - entry_count) % BLACKBOX_MAX_ENTRIES
        for i in range(entry_count):
            slot = (start + i) % BLACKBOX_MAX_ENTRIES
            off = 64 + slot * 8
            t_ms, ev_id, arg0, arg1 = struct.unpack_from("<IBBH", raw, off)
            print(f"  [{i:3d}] {t_ms:9d} ms | {format_event(ev_id, arg0, arg1)}")

    return 0 if (magic == BLACKBOX_MAGIC and version == BLACKBOX_VERSION and stored_crc == calc_crc) else 1


def main() -> int:
    repo_root = Path(__file__).resolve().parent.parent
    default_elf = repo_root / "build" / "meletrix_zoom65_v2_wireless_vial.elf"
    hid_tool = repo_root / "tools" / "zoom65_blackbox_hid"

    ap = argparse.ArgumentParser(description="Decode Zoom65 V2 Blackbox flight recorder & crash dumps")
    ap.add_argument("file", nargs="?", type=Path, help="Offline 1024-byte blackbox .bin file")
    ap.add_argument("--live-ram", action="store_true", help="Dump and decode live .noinit SRAM via USB Raw HID")
    ap.add_argument("--live-flash", action="store_true", help="Dump and decode Flash crash sector via USB Raw HID")
    ap.add_argument("--elf", type=Path, default=default_elf, help="ELF file for PC/LR symbolization")
    args = ap.parse_args()

    if args.live_ram or args.live_flash:
        if not hid_tool.is_file():
            print(f"ERROR: {hid_tool} not built yet. Run: make tools", file=sys.stderr)
            return 1
        cmd = "dump-ram" if args.live_ram else "dump-flash"
        with tempfile.NamedTemporaryFile(suffix=".bin") as tmp:
            res = subprocess.run([str(hid_tool), cmd, tmp.name])
            if res.returncode != 0:
                return res.returncode
            return decode_bytes(Path(tmp.name).read_bytes(), args.elf)

    if args.file is None:
        ap.print_help()
        return 1
    return decode_bytes(args.file.read_bytes(), args.elf)


if __name__ == "__main__":
    sys.exit(main())
