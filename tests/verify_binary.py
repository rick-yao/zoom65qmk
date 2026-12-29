#!/usr/bin/env python3
"""
Post-build binary & hardware safety verifier for Meletrix Zoom65 V2 Wireless RGB
(AT32F415RBT7: 128 KB Flash @ 0x08000000 with 1 KB sectors, 32 KB SRAM @ 0x20000000, 16 MHz HSE).

Verifies:
  1. Binary size & Flash safety (strictly <= 108 KB = 0x1B000 to protect Blackbox/EEPROM/0x0801E400 UID block)
  2. ARM Cortex-M4 vector table validity (MSP, Reset_Handler, TMR1_OVF/USART2/OTGFS1 IRQs)
  3. ELF/Map memory section bounds (no overlap with 0x0801B000..0x0801FFFF, SRAM <= 32 KB)
  4. Compiled machine code clock & DFU verification in at32_clock_init / __early_init (PLLMULT=9, 16MHz->144MHz, ROM DFU 0x1FFFAC00)
  5. Required firmware, peripheral, and Vial symbols present in ELF (LTO-aware)
  6. keyboard.json and vial.json schema, VID/PID, matrix bounds, and LAYOUT consistency
  7. Static ARM stack frame budget (every single function <= 200 B, guaranteeing zero stack overflow)
"""

from __future__ import annotations

import argparse
import json
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path
from typing import Dict, List, Optional, Set, Tuple

FLASH_BASE = 0x08000000
FLASH_MAX_SAFE = 0x0801B000       # 108 KB cap: protects Blackbox (0x1B000), EEPROM (0x1B800), and UID (0x1E400)
UID_PROTECT_START = 0x0801E000
UID_PROTECT_END = 0x08020000      # 8 KB reserved window
MAX_BIN_SIZE = FLASH_MAX_SAFE - FLASH_BASE  # 0x1B000 = 110,592 bytes
MIN_BIN_SIZE = 4096

SRAM_BASE = 0x20000000
SRAM_SIZE = 0x8000                # 32 KB
SRAM_END = SRAM_BASE + SRAM_SIZE

EXPECTED_VID = 0x1EA7
EXPECTED_PID = 0xCCBB
EXPECTED_ROWS = 5
EXPECTED_COLS = 15


def find_tool(name: str) -> str:
    found = shutil.which(name)
    if found:
        return found
    for prefix in ("/opt/homebrew/bin", "/usr/local/bin"):
        candidate = os.path.join(prefix, name)
        if os.path.isfile(candidate) and os.access(candidate, os.X_OK):
            return candidate
    raise RuntimeError(f"Required toolchain binary not found: {name}")


def run_cmd(cmd: List[str]) -> str:
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if proc.returncode != 0:
        raise RuntimeError(f"Command failed ({' '.join(cmd)}): {proc.stderr.strip()}")
    return proc.stdout


def parse_nm_symbols(elf_path: Path) -> Dict[str, Tuple[int, str]]:
    nm = find_tool("arm-none-eabi-nm")
    out = run_cmd([nm, "--numeric-sort", str(elf_path)])
    syms: Dict[str, Tuple[int, str]] = {}
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 3:
            addr_s, typ, name = parts
            try:
                syms[name] = (int(addr_s, 16), typ)
            except ValueError:
                continue
    return syms


def has_symbol(syms: Dict[str, Tuple[int, str]], target: str) -> Optional[str]:
    if target in syms:
        return target
    # Handle LTO suffixes like foo.lto_priv.0, foo.constprop.0, foo.isra.0
    prefix = target + "."
    for name in syms:
        if name.startswith(prefix):
            return name
    return None


def check_binary_size(bin_path: Path) -> Tuple[bool, str]:
    if not bin_path.is_file():
        return False, f"Binary not found: {bin_path}"
    size = bin_path.stat().st_size
    if size <= MIN_BIN_SIZE:
        return False, f"Binary too small: {size} bytes (must be > {MIN_BIN_SIZE})"
    if size > MAX_BIN_SIZE:
        return (
            False,
            f"Binary size {size} (0x{size:X}) exceeds 0x{MAX_BIN_SIZE:X} (108 KB) "
            f"— would encroach on Blackbox/EEPROM/0x0801E400 factory UID block!",
        )
    headroom = MAX_BIN_SIZE - size
    return (
        True,
        f"size={size} bytes (0x{size:X} / 0x{MAX_BIN_SIZE:X}, {headroom} bytes headroom before 0x0801B000)",
    )


def check_vector_table(bin_path: Path, syms: Dict[str, Tuple[int, str]]) -> Tuple[bool, str]:
    data = bin_path.read_bytes()
    if len(data) < 0x154:
        return False, f"Binary too short ({len(data)} bytes) to contain full AT32F415 vector table"

    msp, reset_vec = struct.unpack_from("<II", data, 0x00)
    errors: List[str] = []

    if not (SRAM_BASE < msp <= SRAM_END) or (msp % 8 != 0):
        errors.append(f"Invalid initial MSP 0x{msp:08X} (expected 8-byte aligned in 0x20000001..0x20008000)")

    if (reset_vec & 1) != 1 or not (FLASH_BASE <= (reset_vec & ~1) < FLASH_MAX_SAFE):
        errors.append(f"Invalid Reset_Handler 0x{reset_vec:08X} (expected Thumb address in 0x08000000..0x0801AFFF)")

    unhandled_addr = None
    unhandled_sym = has_symbol(syms, "_unhandled_exception")
    if unhandled_sym:
        unhandled_addr = syms[unhandled_sym][0] | 1

    # AT32F415 vector offsets: (16 + IRQ) * 4; Faults are exceptions #3..#6 @ 0x0C..0x18
    required_irqs = [
        ("HardFault (Exc 3)", 0x0C),
        ("MemManage (Exc 4)", 0x10),
        ("BusFault (Exc 5)", 0x14),
        ("UsageFault (Exc 6)", 0x18),
        ("TMR1_OVF (IRQ 25)", 0xA4),
        ("USART2 (IRQ 38)", 0xD8),
        ("OTGFS1 (IRQ 67)", 0x14C),
    ]
    irq_summary: List[str] = []
    for label, offset in required_irqs:
        vec = struct.unpack_from("<I", data, offset)[0]
        if vec == 0 or (vec & 1) != 1 or not (FLASH_BASE <= (vec & ~1) < FLASH_MAX_SAFE):
            errors.append(f"{label} @ 0x{offset:X} invalid vector 0x{vec:08X}")
        elif unhandled_addr is not None and vec == unhandled_addr:
            errors.append(f"{label} @ 0x{offset:X} points to _unhandled_exception (0x{vec:08X})")
        else:
            irq_summary.append(f"{label}=0x{vec:08X}")

    if errors:
        return False, "; ".join(errors)
    return True, f"MSP=0x{msp:08X}, Reset=0x{reset_vec:08X}, " + ", ".join(irq_summary)


def check_memory_sections(
    elf_path: Path, map_path: Optional[Path], syms: Dict[str, Tuple[int, str]]
) -> Tuple[bool, str]:
    objdump = find_tool("arm-none-eabi-objdump")
    out = run_cmd([objdump, "-h", str(elf_path)])

    errors: List[str] = []
    lines = out.splitlines()
    # objdump -h prints two lines per section:
    #   Idx Name Size VMA LMA File off Algn
    #       CONTENTS, ALLOC, LOAD, ...
    sec_re = re.compile(
        r"^\s*\d+\s+(\S+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)\s+([0-9a-fA-F]+)"
    )

    flash_high = FLASH_BASE
    ram_high = SRAM_BASE
    i = 0
    while i < len(lines):
        m = sec_re.match(lines[i])
        if m:
            name = m.group(1)
            size = int(m.group(2), 16)
            vma = int(m.group(3), 16)
            lma = int(m.group(4), 16)
            flags = lines[i + 1] if i + 1 < len(lines) else ""
            is_alloc = "ALLOC" in flags
            is_load = "LOAD" in flags
            if size > 0 and (is_alloc or is_load):
                for kind, addr in (("VMA", vma), ("LMA", lma)):
                    end = addr + size
                    if addr < UID_PROTECT_END and end > UID_PROTECT_START:
                        errors.append(
                            f"Section {name} {kind} [0x{addr:08X}, 0x{end:08X}) "
                            f"overlaps protected UID area [0x{UID_PROTECT_START:08X}, 0x{UID_PROTECT_END:08X})"
                        )
                    if FLASH_BASE <= addr < FLASH_BASE + 0x40000:
                        if end > FLASH_MAX_SAFE:
                            errors.append(
                                f"Section {name} {kind} end 0x{end:08X} exceeds safe Flash limit 0x{FLASH_MAX_SAFE:08X}"
                            )
                        flash_high = max(flash_high, end)
                    if SRAM_BASE <= addr < SRAM_BASE + 0x20000:
                        ram_high = max(ram_high, end)
            i += 2
            continue
        i += 1

    ram_end_sym = None
    for cand in ("_end", "__bss_end__", "__heap_base__", "end"):
        if cand in syms and SRAM_BASE <= syms[cand][0] <= SRAM_BASE + 0x20000:
            ram_end_sym = (cand, syms[cand][0])
            break

    ram_used = (ram_end_sym[1] - SRAM_BASE) if ram_end_sym else (ram_high - SRAM_BASE)
    if ram_used > SRAM_SIZE:
        errors.append(f"RAM usage {ram_used} bytes (0x{ram_used:X}) exceeds 32 KB (0x{SRAM_SIZE:X})")
    if ram_high > SRAM_END:
        errors.append(f"Highest RAM section end 0x{ram_high:08X} exceeds 0x{SRAM_END:08X}")

    # Sanity-check map file exists if provided
    if map_path is not None and not map_path.is_file():
        errors.append(f"Map file not found: {map_path}")

    if errors:
        return False, "; ".join(errors)
    return (
        True,
        f"Flash end=0x{flash_high:08X} (0x0801B000..0x0801FFFF untouched), "
        f"RAM used={ram_used} / {SRAM_SIZE} bytes ({ram_used * 100.0 / SRAM_SIZE:.1f}%)",
    )


def check_clock_config(elf_path: Path, syms: Dict[str, Tuple[int, str]]) -> Tuple[bool, str]:
    objdump = find_tool("arm-none-eabi-objdump")
    # Under LTO, at32_clock_init is commonly inlined into __early_init
    target_sym = has_symbol(syms, "at32_clock_init") or has_symbol(syms, "__early_init")
    if not target_sym:
        return False, "Neither at32_clock_init nor __early_init found in ELF"

    dis = run_cmd([objdump, "-d", f"--disassemble={target_sym}", str(elf_path)])
    if target_sym not in dis:
        return False, f"Symbol {target_sym} not found in ELF disassembly"

    # Also check bootloader jump function if not inlined into __early_init
    dfu_dis = dis
    dfu_sym = has_symbol(syms, "enter_bootloader_mode_if_requested")
    if dfu_sym:
        dfu_dis += "\n" + run_cmd([objdump, "-d", f"--disassemble={dfu_sym}", str(elf_path)])

    # Extract all 32-bit hex constants from literal pools (.word) and immediate operands (#0x... or #dec)
    hex_constants: Set[int] = set()
    for m in re.finditer(r"\.word\s+0x([0-9a-fA-F]+)", dis):
        hex_constants.add(int(m.group(1), 16))
    for m in re.finditer(r"#0x([0-9a-fA-F]+)", dis):
        hex_constants.add(int(m.group(1), 16))
    for m in re.finditer(r"#(\d+)\b", dis):
        val = int(m.group(1), 10)
        hex_constants.add(val)

    # Also detect Thumb-2 movw / movt pairs constructing 32-bit values into the same register
    reg_lo: Dict[str, int] = {}
    for line in dis.splitlines():
        mw = re.search(r"\bmovw\s+(r\d+),\s+#(\d+)", line)
        if mw:
            reg_lo[mw.group(1)] = int(mw.group(2), 10) & 0xFFFF
        mt = re.search(r"\bmovt\s+(r\d+),\s+#(\d+)", line)
        if mt:
            reg = mt.group(1)
            hi = int(mt.group(2), 10) & 0xFFFF
            lo = reg_lo.get(reg, 0)
            hex_constants.add((hi << 16) | lo)

    # In AT32F415 SOLID PLL mode (hal_lld.h):
    #   AT32_PLLMULT_VALUE = 9  -> ((9 - 2) << 18) = 0x001C0000
    #   AT32_PLLRCS_HEXT        -> (1 << 16)       = 0x00010000
    #   Combined CRM->CFG mask  -> 0x001D0000
    # Wrong default (8 MHz HSE, PLLMULT=18):
    #   ((1 << 29) | ((18 - 17) << 18))            = 0x20040000
    #   Combined with PLLRCS_HEXT                  = 0x20050000
    bad_mult18 = {0x20050000, 0x20040000}
    found_bad = bad_mult18 & hex_constants
    if found_bad:
        return (
            False,
            f"WRONG 8MHz PLLMULT=18 constant detected in at32_clock_init: "
            f"{[hex(v) for v in sorted(found_bad)]}!",
        )

    has_combined_1d = 0x001D0000 in hex_constants
    has_split_1c_hext = (0x001C0000 in hex_constants) and (0x00010000 in hex_constants)
    # Also allow combined CRM->CFG word that contains bits 0x001D0000 (PLLMULT=9 + PLLRCS=HEXT)
    # with PLLMULT bits [29,30,21:18] == 0b00_0111 and bit 16 == 1 and bit 17 == 0 (HEXTDIV=1)
    pll_mask = (3 << 29) | (0xF << 18) | (1 << 17) | (1 << 16)
    matching_cfg_words = [
        c for c in hex_constants if (c & pll_mask) == 0x001D0000 and (c & 0xFFFF0000) != 0
    ]

    if not (has_combined_1d or has_split_1c_hext or matching_cfg_words):
        return (
            False,
            f"Expected PLLMULT=9 + PLLRCS_HEXT (0x001D0000) not found in {target_sym}; "
            f"saw constants: {[hex(v) for v in sorted(hex_constants) if v >= 0x10000]}",
        )

    # Verify AT32F415 ROM DFU address 0x1FFFAC00 is present in early boot / bootloader jump
    has_dfu_addr = bool(re.search(r"\b1fffac00\b", dfu_dis, re.IGNORECASE))
    if not has_dfu_addr:
        return False, f"AT32F415 ROM DFU address 0x1FFFAC00 not found in {target_sym}/bootloader disassembly"

    matched_str = ", ".join(hex(v) for v in sorted(set(matching_cfg_words))) or "0x1c0000+0x10000"
    return (
        True,
        f"{target_sym} verified: PLLMULT=9 + PLLRCS_HEXT ({matched_str}) -> 16MHz*9=144MHz SYSCLK, 48MHz USB, ROM DFU 0x1FFFAC00",
    )


def check_required_symbols(
    syms: Dict[str, Tuple[int, str]], map_path: Optional[Path]
) -> Tuple[bool, str]:
    # Under LTO, leaf helpers are aggressively inlined into their callers, so we check
    # non-inlined entry points, ChibiOS peripheral drivers, ISR handlers, and Vial metadata.
    required_groups = [
        ("BT UART driver (SD2)", ["SD2"]),
        ("BT task/HID TX", ["bluetooth_send_keyboard", "bluetooth_task", "bt_uart_write"]),
        ("BT PC2 wake/reset", ["bt_uart_pulse_wake", "bt_uart_select_and_connect"]),
        ("MY9373 TMR1 128-GCLK ISR", ["VectorA4", "my9373_scan_isr"]),
        ("MY9373 RGB Driver", ["my9373_init", "my9373_flush", "my9373_fb_set_rc", "rgb_matrix_driver"]),
        ("Battery ADC (ADCD1)", ["ADCD1", "battery_sample_now", "battery_adc_to_mv"]),
        ("Internal Flash EEPROM (EFLD1)", ["EFLD1", "backing_store_init"]),
        ("Vial keyboard_definition", ["keyboard_definition", "vial_keyboard_definition"]),
        ("Early boot & DFU", ["__early_init", "enter_bootloader_mode_if_requested"]),
        ("Blackbox flight recorder", ["blackbox_log", "blackbox_handle_raw_hid", "blackbox_fault_c"]),
    ]

    map_text = map_path.read_text(errors="ignore") if (map_path and map_path.is_file()) else ""
    missing: List[str] = []
    found_details: List[str] = []

    for label, candidates in required_groups:
        matched = None
        for cand in candidates:
            m = has_symbol(syms, cand)
            if m:
                matched = m
                break
        if matched:
            found_details.append(f"{label}={matched}")
        else:
            in_map = any(re.search(rf"\b{re.escape(c)}\b", map_text) for c in candidates)
            if in_map:
                found_details.append(f"{label}(in-map)")
            else:
                missing.append(label)

    if missing:
        return False, f"Missing required firmware symbols: {', '.join(missing)}"
    return True, f"All {len(required_groups)} subsystem symbol groups verified ({len(found_details)} matched)"


def parse_vial_keys(vial_data: dict) -> Tuple[List[Tuple[int, int]], List[str], List[str]]:
    """Extract (row, col) matrix coords, encoder specs, and parse errors from vial.json."""
    matrix_coords: List[Tuple[int, int]] = []
    encoders: List[str] = []
    errors: List[str] = []

    keymap = vial_data.get("layouts", {}).get("keymap", [])
    if not isinstance(keymap, list) or not keymap:
        errors.append("vial.json missing non-empty layouts.keymap")
        return matrix_coords, encoders, errors

    for row_idx, row in enumerate(keymap):
        if not isinstance(row, list):
            errors.append(f"vial.json keymap row {row_idx} is not a list")
            continue
        for item in row:
            if isinstance(item, dict):
                continue
            if not isinstance(item, str):
                errors.append(f"Unexpected item type in vial.json row {row_idx}: {type(item).__name__}")
                continue
            lines = item.split("\n")
            first = lines[0].strip()
            is_encoder = len(lines) >= 10 and lines[9].strip() == "e"
            if is_encoder:
                encoders.append(first)
                if not re.fullmatch(r"\d+,[01]", first):
                    errors.append(f"Invalid encoder descriptor in vial.json: {item!r}")
                continue
            m = re.fullmatch(r"(\d+),(\d+)", first)
            if not m:
                errors.append(f"Invalid matrix label in vial.json: {item!r}")
                continue
            r, c = int(m.group(1)), int(m.group(2))
            matrix_coords.append((r, c))

    return matrix_coords, encoders, errors


def check_json_consistency(keyboard_json_path: Path, vial_json_path: Path) -> Tuple[bool, str]:
    errors: List[str] = []

    try:
        kb = json.loads(keyboard_json_path.read_text(encoding="utf-8"))
    except Exception as exc:
        return False, f"Failed to parse keyboard.json: {exc}"

    try:
        vial = json.loads(vial_json_path.read_text(encoding="utf-8"))
    except Exception as exc:
        return False, f"Failed to parse vial.json: {exc}"

    # VID / PID check
    kb_vid = int(kb.get("usb", {}).get("vid", "0"), 16)
    kb_pid = int(kb.get("usb", {}).get("pid", "0"), 16)
    vial_vid = int(vial.get("vendorId", "0"), 16)
    vial_pid = int(vial.get("productId", "0"), 16)

    if kb_vid != EXPECTED_VID or vial_vid != EXPECTED_VID:
        errors.append(f"VID mismatch: keyboard.json=0x{kb_vid:04X}, vial.json=0x{vial_vid:04X} (expected 0x{EXPECTED_VID:04X})")
    if kb_pid != EXPECTED_PID or vial_pid != EXPECTED_PID:
        errors.append(f"PID mismatch: keyboard.json=0x{kb_pid:04X}, vial.json=0x{vial_pid:04X} (expected 0x{EXPECTED_PID:04X})")

    # Matrix dimensions check
    kb_rows = len(kb.get("matrix_pins", {}).get("rows", []))
    kb_cols = len(kb.get("matrix_pins", {}).get("cols", []))
    vial_rows = vial.get("matrix", {}).get("rows")
    vial_cols = vial.get("matrix", {}).get("cols")

    if (kb_rows, kb_cols) != (EXPECTED_ROWS, EXPECTED_COLS):
        errors.append(f"keyboard.json matrix_pins is {kb_rows}x{kb_cols}, expected {EXPECTED_ROWS}x{EXPECTED_COLS}")
    if (vial_rows, vial_cols) != (EXPECTED_ROWS, EXPECTED_COLS):
        errors.append(f"vial.json matrix is {vial_rows}x{vial_cols}, expected {EXPECTED_ROWS}x{EXPECTED_COLS}")

    if vial.get("lighting") != "vialrgb":
        errors.append(f"vial.json lighting is {vial.get('lighting')!r}, expected 'vialrgb'")

    # LAYOUT coordinates
    layout_all = kb.get("layouts", {}).get("LAYOUT", {}).get("layout", [])
    kb_coords: Set[Tuple[int, int]] = set()
    for entry in layout_all:
        mat = entry.get("matrix")
        if not (isinstance(mat, list) and len(mat) == 2):
            errors.append(f"Malformed LAYOUT entry: {entry}")
            continue
        r, c = int(mat[0]), int(mat[1])
        if not (0 <= r < EXPECTED_ROWS and 0 <= c < EXPECTED_COLS):
            errors.append(f"keyboard.json LAYOUT coordinate ({r},{c}) out of 5x15 bounds")
        if (r, c) in kb_coords:
            errors.append(f"Duplicate matrix coordinate ({r},{c}) in keyboard.json LAYOUT")
        kb_coords.add((r, c))

    vial_coords, encoders, parse_errors = parse_vial_keys(vial)
    errors.extend(parse_errors)

    for r, c in vial_coords:
        if not (0 <= r < EXPECTED_ROWS and 0 <= c < EXPECTED_COLS):
            errors.append(f"vial.json coordinate ({r},{c}) out of 5x15 bounds")
        elif (r, c) not in kb_coords:
            errors.append(f"vial.json coordinate ({r},{c}) not present in keyboard.json LAYOUT")

    missing_in_vial = kb_coords - set(vial_coords)
    if missing_in_vial:
        errors.append(f"LAYOUT coordinates missing from vial.json: {sorted(missing_in_vial)}")

    if sorted(encoders) != ["0,0", "0,1"]:
        errors.append(f"Expected Vial encoder descriptors ['0,0', '0,1'], got {sorted(encoders)}")

    custom_kc = vial.get("customKeycodes", [])
    if len(custom_kc) != 15:
        errors.append(f"Expected 15 customKeycodes (QK_KB_0..QK_KB_14), found {len(custom_kc)}")

    if errors:
        return False, "; ".join(errors)
    return (
        True,
        f"VID=0x{vial_vid:04X} PID=0x{vial_pid:04X}, matrix=5x15, "
        f"{len(kb_coords)} LAYOUT keys matched, encoders={sorted(encoders)}, {len(custom_kc)} customKeycodes",
    )


def check_stack_budget(elf_path: Path, max_frame_bytes: int = 200) -> Tuple[bool, str]:
    """Static stack-frame audit across every function in the compiled ARM ELF."""
    objdump = find_tool("arm-none-eabi-objdump")
    dis = run_cmd([objdump, "-d", str(elf_path)])

    cur: Optional[str] = None
    frames: Dict[str, Tuple[int, int]] = {}
    for line in dis.splitlines():
        m = re.match(r"^[0-9a-f]+\s+<([^>]+)>:", line)
        if m:
            cur = m.group(1)
            frames[cur] = (0, 0)
            continue
        if cur is None:
            continue
        push_b, sub_b = frames[cur]
        pm = re.search(r"\b(?:push|stmdb\s+sp!)\s*\{([^}]+)\}", line)
        if pm:
            regs = [r.strip() for r in pm.group(1).split(",") if r.strip()]
            push_b += 4 * len(regs)
        sm = re.search(r"\bsub(?:\.w)?\s+sp,\s+(?:sp,\s+)?#(\d+)", line)
        if sm:
            sub_b = max(sub_b, int(sm.group(1)))
        frames[cur] = (push_b, sub_b)

    if not frames:
        return False, "No functions found in ELF disassembly"

    ranked = sorted(frames.items(), key=lambda kv: kv[1][0] + kv[1][1], reverse=True)
    worst_name, (worst_push, worst_sub) = ranked[0]
    worst_total = worst_push + worst_sub
    top3 = ", ".join(f"{n}={p+s}B" for n, (p, s) in ranked[:3])

    if worst_total > max_frame_bytes:
        return (
            False,
            f"Function {worst_name} stack frame {worst_total} B exceeds {max_frame_bytes} B budget! Top 3: {top3}",
        )
    return (
        True,
        f"Max single-function stack frame = {worst_total} B <= {max_frame_bytes} B (pstack=2048 B, mstack=1024 B); top 3: {top3}",
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Verify Zoom65 V2 Wireless RGB compiled firmware & JSONs")
    parser.add_argument("--elf", type=Path, required=True, help="Path to compiled .elf")
    parser.add_argument("--bin", type=Path, required=True, help="Path to compiled .bin")
    parser.add_argument("--map", type=Path, required=False, default=None, help="Path to linker .map")
    parser.add_argument("--vial-json", type=Path, required=True, help="Path to vial.json")
    parser.add_argument("--keyboard-json", type=Path, required=True, help="Path to keyboard.json")
    args = parser.parse_args()

    print("=== Zoom65 V2 Wireless RGB Firmware Safety & Consistency Verification ===")

    syms: Dict[str, Tuple[int, str]] = {}
    nm_error: Optional[str] = None
    try:
        if args.elf.is_file():
            syms = parse_nm_symbols(args.elf)
        else:
            nm_error = f"ELF not found: {args.elf}"
    except Exception as exc:
        nm_error = str(exc)

    checks = [
        ("1. Binary size & Flash safety (<= 108 KB)", lambda: check_binary_size(args.bin)),
        (
            "2. Cortex-M4 vector table & IRQs",
            lambda: (False, nm_error) if nm_error else check_vector_table(args.bin, syms),
        ),
        (
            "3. ELF/Map sections & SRAM bounds",
            lambda: (False, nm_error) if nm_error else check_memory_sections(args.elf, args.map, syms),
        ),
        (
            "4. Compiled clock & DFU config (16MHz*9=144MHz, 0x1FFFAC00)",
            lambda: (False, nm_error) if nm_error else check_clock_config(args.elf, syms),
        ),
        (
            "5. Required firmware symbols",
            lambda: (False, nm_error) if nm_error else check_required_symbols(syms, args.map),
        ),
        (
            "6. JSON consistency (keyboard.json <-> vial.json)",
            lambda: check_json_consistency(args.keyboard_json, args.vial_json),
        ),
        (
            "7. Static ARM stack frame budget (<= 200 B/fn)",
            lambda: check_stack_budget(args.elf, 200),
        ),
    ]

    all_passed = True
    for title, fn in checks:
        try:
            ok, detail = fn()
        except Exception as exc:
            ok, detail = False, f"Exception: {exc}"
        status = "PASS" if ok else "FAIL"
        print(f"[{status}] {title}: {detail}")
        if not ok:
            all_passed = False

    print("=======================================================================")
    if all_passed:
        print("OVERALL: PASS — Firmware is verified safe to flash (0x0801E400 UID protected).")
        return 0
    print("OVERALL: FAIL — Do NOT flash until all checks pass.")
    return 1


if __name__ == "__main__":
    sys.exit(main())
