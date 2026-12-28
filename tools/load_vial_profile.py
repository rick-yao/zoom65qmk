#!/usr/bin/env python3
"""
Load a Vial (.vil) layout profile directly into a connected Zoom65 V2 Wireless RGB
over USB Raw HID (without needing to open the Vial GUI or unlock the keyboard).

Uses tools/zoom65_blackbox_hid raw-batch to send:
  - VIA id_dynamic_keymap_set_buffer (0x13) for all 6 layers (5x15 matrix)
  - Vial vial_set_encoder (0xFE 0x04) for all 6 layers (CCW / CW)
  - Reads back and verifies every single byte!

Usage:
  python3 tools/load_vial_profile.py profiles/rick_personal.vil
"""

from __future__ import annotations

import json
import re
import subprocess
import sys
from pathlib import Path
from typing import Dict, List

ROWS = 5
COLS = 15
LAYERS = 6

# Modifier bit masks matching QMK quantum/modifiers.h
MOD_MASKS = {
    "LCTL": 0x01,
    "LSFT": 0x02,
    "LALT": 0x04,
    "LGUI": 0x08,
    "RCTL": 0x11,
    "RSFT": 0x12,
    "RALT": 0x14,
    "RGUI": 0x18,
    "C": 0x01,
    "S": 0x02,
    "A": 0x04,
    "G": 0x08,
    "LCS": 0x03,
    "LCA": 0x05,
    "LSA": 0x06,
    "LCG": 0x09,
    "LSG": 0x0A,
    "LAG": 0x0C,
    "MEH": 0x07,
    "HYPR": 0x0F,
    "ALL": 0x0F,
}

# Aliases used in .vil JSON that differ from QMK v0.28 keycodes.h names
VIAL_ALIASES = {
    "KC_GESC": "QK_GRAVE_ESCAPE",
    "KC_MUTE": "KC_AUDIO_MUTE",
    "KC_VOLU": "KC_AUDIO_VOL_UP",
    "KC_VOLD": "KC_AUDIO_VOL_DOWN",
    "KC_MNXT": "KC_MEDIA_NEXT_TRACK",
    "KC_MPRV": "KC_MEDIA_PREV_TRACK",
    "KC_MPLY": "KC_MEDIA_PLAY_PAUSE",
    "KC_BRIU": "KC_BRIGHTNESS_UP",
    "KC_BRID": "KC_BRIGHTNESS_DOWN",
    "KC_TRNS": "KC_TRANSPARENT",
    "_______": "KC_TRANSPARENT",
    "XXXXXXX": "KC_NO",
}


def load_qmk_keycodes(repo_root: Path) -> Dict[str, int]:
    """Parse exact 16-bit keycode definitions directly from vial-qmk/quantum/keycodes.h."""
    hdr = repo_root / "vial-qmk" / "quantum" / "keycodes.h"
    if not hdr.is_file():
        raise FileNotFoundError(f"Missing {hdr}; run `make setup` first.")

    text = hdr.read_text(encoding="utf-8", errors="ignore")
    # Pass 1: numeric constants
    table: Dict[str, int] = {}
    aliases: List[tuple[str, str]] = []
    for m in re.finditer(r"\b([A-Z][A-Z0-9_]+)\s*=\s*(0x[0-9A-Fa-f]+|[0-9]+|[A-Z][A-Z0-9_]+)\b", text):
        name, val = m.group(1), m.group(2)
        if val.startswith("0x") or val.startswith("0X") or val.isdigit():
            table[name] = int(val, 0)
        else:
            aliases.append((name, val))

    # Pass 2: resolve alias chains
    for _ in range(5):
        changed = False
        for name, target in aliases:
            if name not in table and target in table:
                table[name] = table[target]
                changed = True
        if not changed:
            break

    # Vial USER00..USER31 map to QK_KB_0..QK_KB_31 (0x7E00..0x7E1F)
    qk_kb_0 = table.get("QK_KB_0", 0x7E00)
    for i in range(32):
        table[f"USER{i:02d}"] = qk_kb_0 + i

    for k, target in VIAL_ALIASES.items():
        if target in table:
            table[k] = table[target]

    return table


def resolve_keycode(kc: object, table: Dict[str, int]) -> int:
    if isinstance(kc, int):
        return 0 if kc < 0 else (kc & 0xFFFF)
    if not isinstance(kc, str):
        raise ValueError(f"Unsupported keycode entry: {kc!r}")

    s = kc.strip()
    if s in table:
        return table[s]
    if s.startswith("0x") or s.startswith("0X"):
        return int(s, 16) & 0xFFFF

    # Layer functions: MO(n), TO(n), TG(n), DF(n), OSL(n), TT(n)
    m = re.fullmatch(r"(MO|TO|TG|DF|OSL|TT)\((\d+)\)", s)
    if m:
        fn, layer = m.group(1), int(m.group(2))
        bases = {
            "TO": table.get("QK_TO", 0x5200),
            "MO": table.get("QK_MOMENTARY", 0x5220),
            "DF": table.get("QK_DEF_LAYER", 0x5240),
            "TG": table.get("QK_TOGGLE_LAYER", 0x5260),
            "OSL": table.get("QK_ONE_SHOT_LAYER", 0x5280),
            "TT": table.get("QK_LAYER_TAP_TOGGLE", 0x52C0),
        }
        return bases[fn] | (layer & 0x1F)

    # Layer-Tap: LT(n, KC_xxx) or LTn(KC_xxx)
    m = re.fullmatch(r"LT\((\d+)\s*,\s*([^)]+)\)", s)
    if m:
        layer = int(m.group(1))
        inner = resolve_keycode(m.group(2), table)
        return table.get("QK_LAYER_TAP", 0x4000) | ((layer & 0x0F) << 8) | (inner & 0xFF)

    # Mod-Tap: LCTL_T(kc), LCG_T(kc), MT(mod, kc), etc.
    m = re.fullmatch(r"([A-Z]+)_T\(([^)]+)\)", s)
    if m and m.group(1) in MOD_MASKS:
        mod = MOD_MASKS[m.group(1)]
        inner = resolve_keycode(m.group(2), table)
        return table.get("QK_MOD_TAP", 0x2000) | ((mod & 0x1F) << 8) | (inner & 0xFF)

    # Mod wrappers: LCTL(kc), LGUI(kc), C(kc), S(kc), etc.
    m = re.fullmatch(r"([A-Z]+)\(([^)]+)\)", s)
    if m and m.group(1) in MOD_MASKS:
        mod = MOD_MASKS[m.group(1)]
        inner = resolve_keycode(m.group(2), table)
        return ((mod & 0x1F) << 8) | (inner & 0xFF)

    raise ValueError(f"Unknown keycode string in .vil profile: {s!r}")


def raw_batch(hid_bin: Path, packets: List[bytes]) -> List[bytes]:
    stdin_text = "\n".join(p.hex().upper() for p in packets) + "\n"
    proc = subprocess.run(
        [str(hid_bin), "raw-batch"],
        input=stdin_text,
        text=True,
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    if proc.returncode != 0:
        raise RuntimeError(f"zoom65_blackbox_hid raw-batch failed: {proc.stderr.strip()}")
    lines = [ln.strip() for ln in proc.stdout.splitlines() if ln.strip()]
    if len(lines) != len(packets):
        raise RuntimeError(f"Expected {len(packets)} replies, got {len(lines)}")
    return [bytes.fromhex(ln) for ln in lines]


def main() -> int:
    if len(sys.argv) < 2:
        print(f"Usage: {sys.argv[0]} <profile.vil>", file=sys.stderr)
        return 1

    vil_path = Path(sys.argv[1]).resolve()
    repo_root = Path(__file__).resolve().parent.parent
    hid_bin = repo_root / "tools" / "zoom65_blackbox_hid"
    if not hid_bin.is_file():
        print(f"ERROR: Missing {hid_bin}; run `make tools` first.", file=sys.stderr)
        return 1

    table = load_qmk_keycodes(repo_root)
    profile = json.loads(vil_path.read_text(encoding="utf-8"))

    layout = profile.get("layout", [])
    if len(layout) != LAYERS:
        raise ValueError(f"Expected {LAYERS} layers, got {len(layout)}")

    # Build flat 900-byte big-endian keymap buffer (6 layers x 5 rows x 15 cols x 2 bytes)
    buf = bytearray()
    for l_idx, layer in enumerate(layout):
        if len(layer) != ROWS:
            raise ValueError(f"Layer {l_idx}: expected {ROWS} rows, got {len(layer)}")
        for r_idx, row in enumerate(layer):
            if len(row) != COLS:
                raise ValueError(f"Layer {l_idx} row {r_idx}: expected {COLS} cols, got {len(row)}")
            for kc in row:
                code = resolve_keycode(kc, table)
                buf.append((code >> 8) & 0xFF)
                buf.append(code & 0xFF)

    # 1. Write full keymap buffer in 28-byte chunks via id_dynamic_keymap_set_buffer (0x13)
    write_pkts: List[bytes] = []
    for off in range(0, len(buf), 28):
        chunk = buf[off : off + 28]
        pkt = bytes([0x13, (off >> 8) & 0xFF, off & 0xFF, len(chunk)]) + bytes(chunk)
        write_pkts.append(pkt.ljust(32, b"\x00"))

    # 2. Write encoder map via vial_set_encoder (0xFE 0x04 layer enc_idx dir kc_hi kc_lo)
    enc_layout = profile.get("encoder_layout", [])
    enc_expected: List[tuple[int, int, int, int]] = []
    for l_idx, layer_encs in enumerate(enc_layout):
        for e_idx, dirs in enumerate(layer_encs):
            # Vial .vil order: [ccw, cw] -> QMK dir 0 = CCW, dir 1 = CW
            for d_idx, kc in enumerate(dirs[:2]):
                code = resolve_keycode(kc, table)
                pkt = bytes([0xFE, 0x04, l_idx, e_idx, d_idx, (code >> 8) & 0xFF, code & 0xFF])
                write_pkts.append(pkt.ljust(32, b"\x00"))
                enc_expected.append((l_idx, e_idx, d_idx, code))

    # 2b. Write supported QMK Settings (e.g. QSID 21 = Magic/OS swap flags) via 0xFE 0x0B
    settings = profile.get("settings", {})
    settings_expected: List[tuple[int, int]] = []
    if isinstance(settings, dict) and "21" in settings:
        val = int(settings["21"]) & 0xFFFFFFFF
        pkt = bytes([0xFE, 0x0B, 21, 0]) + val.to_bytes(4, "little")
        write_pkts.append(pkt.ljust(32, b"\x00"))
        settings_expected.append((21, val))

    raw_batch(hid_bin, write_pkts)

    # 3. Read back full keymap buffer via id_dynamic_keymap_get_buffer (0x12) and verify 100% match
    read_pkts: List[bytes] = []
    for off in range(0, len(buf), 28):
        sz = min(28, len(buf) - off)
        pkt = bytes([0x12, (off >> 8) & 0xFF, off & 0xFF, sz])
        read_pkts.append(pkt.ljust(32, b"\x00"))

    replies = raw_batch(hid_bin, read_pkts)
    readback = bytearray()
    for off, rep in zip(range(0, len(buf), 28), replies):
        sz = min(28, len(buf) - off)
        readback.extend(rep[4 : 4 + sz])

    if readback != buf:
        mismatches = sum(1 for a, b in zip(readback, buf) if a != b)
        print(f"ERROR: Keymap readback verification failed ({mismatches} mismatched bytes)!", file=sys.stderr)
        return 1

    # 4. Read back encoder map via vial_get_encoder (0xFE 0x03 layer idx -> [ccw_hi, ccw_lo, cw_hi, cw_lo])
    if enc_expected:
        pairs = {}
        for l, e, d, want in enc_expected:
            pairs.setdefault((l, e), {})[d] = want
        pair_keys = list(pairs.keys())
        enc_read_pkts = [bytes([0xFE, 0x03, l, e]).ljust(32, b"\x00") for (l, e) in pair_keys]
        enc_reps = raw_batch(hid_bin, enc_read_pkts)
        for (l, e), rep in zip(pair_keys, enc_reps):
            got_ccw = (rep[0] << 8) | rep[1]
            got_cw = (rep[2] << 8) | rep[3]
            if 0 in pairs[(l, e)] and got_ccw != pairs[(l, e)][0]:
                print(f"ERROR: Encoder L{l} E{e} CCW mismatch: wrote 0x{pairs[(l, e)][0]:04X}, read 0x{got_ccw:04X}", file=sys.stderr)
                return 1
            if 1 in pairs[(l, e)] and got_cw != pairs[(l, e)][1]:
                print(f"ERROR: Encoder L{l} E{e} CW mismatch: wrote 0x{pairs[(l, e)][1]:04X}, read 0x{got_cw:04X}", file=sys.stderr)
                return 1

    # 5. Read back QMK Settings via vial_qmk_settings_get (0xFE 0x0A qsid_lo qsid_hi -> [err, val0..val3])
    if settings_expected:
        qs_pkts = [bytes([0xFE, 0x0A, qsid & 0xFF, (qsid >> 8) & 0xFF]).ljust(32, b"\x00") for (qsid, _) in settings_expected]
        qs_reps = raw_batch(hid_bin, qs_pkts)
        for (qsid, want), rep in zip(settings_expected, qs_reps):
            got = int.from_bytes(rep[1:5], "little")
            if rep[0] != 0 or got != want:
                print(f"ERROR: QMK Setting QSID {qsid} mismatch: status={rep[0]} wrote=0x{want:X} read=0x{got:X}", file=sys.stderr)
                return 1

    settings_note = f" + {len(settings_expected)} QMK setting(s)" if settings_expected else ""
    print(
        f"OK: Loaded and verified {vil_path.name} "
        f"({LAYERS} layers / {len(buf)} bytes + {len(enc_expected)} encoder mappings{settings_note})."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
