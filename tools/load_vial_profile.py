#!/usr/bin/env python3
"""
Load a Vial (.vil) layout profile directly into a connected Zoom65 V2 Wireless RGB
over USB Raw HID (without needing to open the Vial GUI or unlock the keyboard).

Uses tools/zoom65_blackbox_hid raw-batch to send:
  - VIA id_dynamic_keymap_set_buffer (0x13) for all 6 layers (5x15 matrix)
  - Vial vial_set_encoder (0xFE 0x04) for all 6 layers (CCW / CW)
  - Vial vial_qmk_settings_set (0xFE 0x0B) for all standard QMK Settings in .vil
  - VIA id_set_keyboard_value / layout_options (0x03 0x02)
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

# Modifier bit masks matching QMK quantum/modifiers.h (5-bit QMK mod mask: bit4=R, bit3=G, bit2=A, bit1=S, bit0=C)
MOD_MASKS = {
    "LCTL": 0x01,
    "LSFT": 0x02,
    "LALT": 0x04,
    "LGUI": 0x08,
    "LOPT": 0x04,
    "LCMD": 0x08,
    "LWIN": 0x08,
    "RCTL": 0x11,
    "RSFT": 0x12,
    "RALT": 0x14,
    "RGUI": 0x18,
    "ROPT": 0x14,
    "RCMD": 0x18,
    "RWIN": 0x18,
    "ALGR": 0x14,
    "CTL": 0x01,
    "SFT": 0x02,
    "ALT": 0x04,
    "GUI": 0x08,
    "OPT": 0x04,
    "CMD": 0x08,
    "WIN": 0x08,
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
    "LCSG": 0x0B,
    "LCAG": 0x0D,
    "LSAG": 0x0E,
    "C_S": 0x03,
    "SGUI": 0x0A,
    "SCMD": 0x0A,
    "SWIN": 0x0A,
    "RCS": 0x13,
    "RCA": 0x15,
    "RSA": 0x16,
    "RCG": 0x19,
    "RSG": 0x1A,
    "RAG": 0x1C,
    "RCSG": 0x1B,
    "RCAG": 0x1D,
    "RSAG": 0x1E,
    "MEH": 0x07,
    "HYPR": 0x0F,
    "ALL": 0x0F,
}

# MOD_* constants used inside MT(mod, kc), LM(layer, mod), OSM(mod)
MOD_BIT_CONSTS = {
    "MOD_LCTL": 0x01,
    "MOD_LSFT": 0x02,
    "MOD_LALT": 0x04,
    "MOD_LGUI": 0x08,
    "MOD_RCTL": 0x11,
    "MOD_RSFT": 0x12,
    "MOD_RALT": 0x14,
    "MOD_RGUI": 0x18,
    "MOD_HYPR": 0x0F,
    "MOD_MEH": 0x07,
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
    # Legacy VIA/Vial RGB keycode aliases mapped to QMK v0.28 RGB Matrix keycodes
    "RGB_TOG": "RM_TOGG",
    "RGB_MOD": "RM_NEXT",
    "RGB_RMOD": "RM_PREV",
    "RGB_HUI": "RM_HUEU",
    "RGB_HUD": "RM_HUED",
    "RGB_SAI": "RM_SATU",
    "RGB_SAD": "RM_SATD",
    "RGB_VAI": "RM_VALU",
    "RGB_VAD": "RM_VALD",
    "RGB_SPI": "RM_SPDU",
    "RGB_SPD": "RM_SPDD",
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


def parse_mod_expr(expr: str) -> int:
    """Parse a QMK modifier bitmask expression such as 'MOD_LCTL | MOD_LSFT' or '0x05'."""
    acc = 0
    for part in expr.split("|"):
        tok = part.strip()
        if tok in MOD_BIT_CONSTS:
            acc |= MOD_BIT_CONSTS[tok]
        elif tok in MOD_MASKS:
            acc |= MOD_MASKS[tok]
        elif tok.startswith(("0x", "0X")) or tok.isdigit():
            acc |= int(tok, 0)
        else:
            raise ValueError(f"Unknown modifier token in expression: {expr!r}")
    return acc & 0x1F


def split_top_level_args(arg_str: str) -> List[str]:
    """Split comma-separated arguments respecting nested parentheses."""
    parts: List[str] = []
    depth = 0
    start = 0
    for idx, ch in enumerate(arg_str):
        if ch == "(":
            depth += 1
        elif ch == ")":
            depth -= 1
            if depth < 0:
                raise ValueError(f"Unbalanced parentheses in {arg_str!r}")
        elif ch == "," and depth == 0:
            parts.append(arg_str[start:idx].strip())
            start = idx + 1
    if depth != 0:
        raise ValueError(f"Unbalanced parentheses in {arg_str!r}")
    parts.append(arg_str[start:].strip())
    return parts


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

    # Vial macros: M0..M127 -> QK_MACRO (0x7700) + n
    m = re.fullmatch(r"M(\d+)", s)
    if m:
        idx = int(m.group(1))
        if idx > 127:
            raise ValueError(f"Macro index out of range: {s!r}")
        return table.get("QK_MACRO", 0x7700) | idx

    # Functional call syntax: NAME(args...) supporting nested parentheses
    m = re.fullmatch(r"([A-Z0-9_]+)\((.*)\)", s)
    if m:
        fn, raw_args = m.group(1), m.group(2).strip()
        args = split_top_level_args(raw_args)

        # Tap Dance: TD(n) -> QK_TAP_DANCE (0x5700) + n
        if fn == "TD" and len(args) == 1 and args[0].isdigit():
            return table.get("QK_TAP_DANCE", 0x5700) | (int(args[0]) & 0xFF)

        # Layer functions: MO(n), TO(n), TG(n), DF(n), OSL(n), TT(n)
        layer_bases = {
            "TO": table.get("QK_TO", 0x5200),
            "MO": table.get("QK_MOMENTARY", 0x5220),
            "DF": table.get("QK_DEF_LAYER", 0x5240),
            "TG": table.get("QK_TOGGLE_LAYER", 0x5260),
            "OSL": table.get("QK_ONE_SHOT_LAYER", 0x5280),
            "TT": table.get("QK_LAYER_TAP_TOGGLE", 0x52C0),
        }
        if fn in layer_bases and len(args) == 1 and args[0].isdigit():
            return layer_bases[fn] | (int(args[0]) & 0x1F)

        # Layer-Mod: LM(layer, mod)
        if fn == "LM" and len(args) == 2 and args[0].isdigit():
            layer = int(args[0]) & 0x0F
            mod = parse_mod_expr(args[1])
            return table.get("QK_LAYER_MOD", 0x5000) | (layer << 5) | mod

        # One-Shot Modifier: OSM(mod)
        if fn == "OSM" and len(args) == 1:
            mod = parse_mod_expr(args[0])
            return table.get("QK_ONE_SHOT_MOD", 0x52A0) | mod

        # Layer-Tap: LT(n, kc) or LTn(kc)
        if fn == "LT" and len(args) == 2 and args[0].isdigit():
            layer = int(args[0])
            inner = resolve_keycode(args[1], table)
            if inner > 0xFF:
                raise ValueError(f"LT() requires basic 8-bit inner keycode, got 0x{inner:04X} in {s!r}")
            return table.get("QK_LAYER_TAP", 0x4000) | ((layer & 0x0F) << 8) | inner
        lt_short = re.fullmatch(r"LT(\d+)", fn)
        if lt_short and len(args) == 1:
            layer = int(lt_short.group(1))
            inner = resolve_keycode(args[0], table)
            if inner > 0xFF:
                raise ValueError(f"{fn}() requires basic 8-bit inner keycode, got 0x{inner:04X} in {s!r}")
            return table.get("QK_LAYER_TAP", 0x4000) | ((layer & 0x0F) << 8) | inner

        # Mod-Tap: MT(mod_expr, kc)
        if fn == "MT" and len(args) == 2:
            mod = parse_mod_expr(args[0])
            inner = resolve_keycode(args[1], table)
            if inner > 0xFF:
                raise ValueError(f"MT() requires basic 8-bit inner keycode, got 0x{inner:04X} in {s!r}")
            return table.get("QK_MOD_TAP", 0x2000) | ((mod & 0x1F) << 8) | inner

        # Mod-Tap shorthand: LCTL_T(kc), SFT_T(kc), CTL_T(kc), C_S_T(kc), ALL_T(kc), etc.
        if fn.endswith("_T") and len(args) == 1:
            mod_name = fn[:-2]
            if mod_name in MOD_MASKS:
                mod = MOD_MASKS[mod_name]
                inner = resolve_keycode(args[0], table)
                if inner > 0xFF:
                    raise ValueError(f"{fn}() requires basic 8-bit inner keycode, got 0x{inner:04X} in {s!r}")
                return table.get("QK_MOD_TAP", 0x2000) | ((mod & 0x1F) << 8) | inner

        # Recursive mod wrappers: LCTL(kc), LCTL(LSFT(KC_C)), RCS(KC_TAB), etc.
        if fn in MOD_MASKS and len(args) == 1:
            outer_mod = MOD_MASKS[fn]
            inner = resolve_keycode(args[0], table)
            if inner <= 0x1FFF:
                inner_mod = (inner >> 8) & 0x1F
                if inner_mod != 0 and ((inner_mod & 0x10) != (outer_mod & 0x10)):
                    raise ValueError(f"QMK 16-bit keycodes cannot mix left and right modifiers in {s!r}")
                return (((outer_mod | inner_mod) & 0x1F) << 8) | (inner & 0xFF)
            raise ValueError(f"Cannot wrap non-basic/quantum keycode 0x{inner:04X} in modifier {fn}: {s!r}")

    raise ValueError(f"Unknown keycode string in .vil profile: {s!r}")


# Standard Vial QMK Settings (vial-qmk/quantum/qmk_settings.c): QSID -> byte width (little-endian)
QMK_SETTINGS_SIZES: Dict[int, int] = {
    1: 1,   # grave_esc_override
    2: 2,   # combo_term
    3: 1,   # auto_shift
    4: 2,   # auto_shift_timeout
    5: 1,   # osk_tap_toggle
    6: 2,   # osk_timeout
    7: 2,   # tapping_term
    9: 2,   # mousekey_delay
    10: 2,  # mousekey_interval
    11: 2,  # mousekey_move_delta
    12: 2,  # mousekey_max_speed
    13: 2,  # mousekey_time_to_max
    14: 2,  # mousekey_wheel_delay
    15: 2,  # mousekey_wheel_interval
    16: 2,  # mousekey_wheel_max_speed
    17: 2,  # mousekey_wheel_time_to_max
    18: 2,  # tap_code_delay
    19: 2,  # tap_hold_caps_delay
    20: 1,  # tapping_toggle
    21: 4,  # magic_settings (OS swap flags / NKRO)
    22: 1,  # tapping_permissive_hold (bit 0)
    23: 1,  # tapping_hold_on_other_key_press (bit 1)
    24: 1,  # tapping_retro_tapping (bit 2)
    25: 2,  # quick_tap_term
    26: 1,  # tapping_chordal_hold (bit 3)
    27: 2,  # flow_tap_term
}

QMK_SETTINGS_BIT_QSIDS = {22, 23, 24, 26}


def encode_qmk_setting(qsid: int, raw_val: object) -> tuple[bytes, int]:
    """Build a 32-byte vial_qmk_settings_set (0xFE 0x0B) packet and return (packet, normalized_val)."""
    if qsid not in QMK_SETTINGS_SIZES:
        raise ValueError(f"Unsupported QMK Setting QSID: {qsid}")
    sz = QMK_SETTINGS_SIZES[qsid]
    val = int(raw_val)
    if qsid in QMK_SETTINGS_BIT_QSIDS:
        val = 1 if (val & 1) else 0
    max_val = (1 << (8 * sz)) - 1
    if val < 0 or val > max_val:
        raise ValueError(f"QMK Setting QSID {qsid} value {val} out of {sz}-byte range [0, {max_val}]")
    pkt = bytes([0xFE, 0x0B, qsid & 0xFF, (qsid >> 8) & 0xFF]) + val.to_bytes(sz, "little")
    return pkt.ljust(32, b"\x00"), val


def decode_qmk_setting(qsid: int, reply: bytes) -> tuple[int, int]:
    """Parse a vial_qmk_settings_get (0xFE 0x0A) reply -> (status, value).
    Note: vial.c only overwrites reply[1 : 1+sz], leaving request bytes (e.g. qsid_lo in reply[2])
    untouched for 1-byte settings, so we MUST slice strictly by QMK_SETTINGS_SIZES[qsid]."""
    if qsid not in QMK_SETTINGS_SIZES:
        raise ValueError(f"Unsupported QMK Setting QSID: {qsid}")
    sz = QMK_SETTINGS_SIZES[qsid]
    if len(reply) < 1 + sz:
        raise ValueError(f"Truncated QMK Setting reply for QSID {qsid}: len={len(reply)}")
    status = reply[0]
    val = int.from_bytes(reply[1 : 1 + sz], "little")
    return status, val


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

    # 2b. Write all supported QMK Settings via vial_qmk_settings_set (0xFE 0x0B)
    settings = profile.get("settings", {})
    settings_expected: List[tuple[int, int]] = []
    unsupported_settings: List[str] = []
    if isinstance(settings, dict):
        for raw_qsid, raw_val in sorted(settings.items(), key=lambda kv: int(kv[0]) if str(kv[0]).isdigit() else 999999):
            qsid_str = str(raw_qsid)
            if not qsid_str.isdigit():
                unsupported_settings.append(qsid_str)
                continue
            qsid = int(qsid_str)
            if qsid not in QMK_SETTINGS_SIZES:
                unsupported_settings.append(qsid_str)
                continue
            pkt, norm_val = encode_qmk_setting(qsid, raw_val)
            write_pkts.append(pkt)
            settings_expected.append((qsid, norm_val))

    # 2c. Write VIA layout_options (id_set_keyboard_value 0x03, id_layout_options 0x02, 4-byte BE)
    layout_options_expected = None
    if "layout_options" in profile and profile["layout_options"] is not None:
        lo_val = int(profile["layout_options"]) & 0xFFFFFFFF
        pkt = bytes([0x03, 0x02]) + lo_val.to_bytes(4, "big")
        write_pkts.append(pkt.ljust(32, b"\x00"))
        layout_options_expected = lo_val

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

    # 5. Read back QMK Settings via vial_qmk_settings_get (0xFE 0x0A qsid_lo qsid_hi -> [err, val0..val{sz-1}])
    if settings_expected:
        qs_pkts = [bytes([0xFE, 0x0A, qsid & 0xFF, (qsid >> 8) & 0xFF]).ljust(32, b"\x00") for (qsid, _) in settings_expected]
        qs_reps = raw_batch(hid_bin, qs_pkts)
        for (qsid, want), rep in zip(settings_expected, qs_reps):
            status, got = decode_qmk_setting(qsid, rep)
            if status != 0 or got != want:
                print(f"ERROR: QMK Setting QSID {qsid} mismatch: status={status} wrote=0x{want:X} read=0x{got:X}", file=sys.stderr)
                return 1

    # 6. Read back VIA layout_options (0x02 0x02 -> [0x02, 0x02, b3, b2, b1, b0])
    if layout_options_expected is not None:
        lo_rep = raw_batch(hid_bin, [bytes([0x02, 0x02]).ljust(32, b"\x00")])[0]
        got_lo = int.from_bytes(lo_rep[2:6], "big")
        if lo_rep[0] != 0x02 or lo_rep[1] != 0x02 or got_lo != layout_options_expected:
            print(
                f"ERROR: VIA layout_options mismatch: wrote=0x{layout_options_expected:X} read=0x{got_lo:X}",
                file=sys.stderr,
            )
            return 1

    # Warn explicitly if the .vil profile contains dynamic sections not flashed by this CLI tool
    skipped_sections = []
    for sec in ("macro", "tap_dance", "combo", "key_override"):
        entries = profile.get(sec, [])
        if any(e and e != ["KC_NO", "KC_NO", "KC_NO", "KC_NO", 0] and e != ["KC_NO", "KC_NO", "KC_NO", "KC_NO", "KC_NO"] for e in entries if isinstance(entries, list)):
            skipped_sections.append(sec)
    if unsupported_settings:
        skipped_sections.append(f"settings({','.join(sorted(unsupported_settings))})")
    if skipped_sections:
        print(
            f"WARNING: CLI loader writes keymap/encoders/QMK Settings/layout_options only; skipped non-empty sections: "
            f"{', '.join(skipped_sections)} (use Vial GUI to import those).",
            file=sys.stderr,
        )

    settings_note = f" + {len(settings_expected)} QMK setting(s)" if settings_expected else ""
    lo_note = f" + layout_options={layout_options_expected}" if layout_options_expected is not None else ""
    print(
        f"OK: Loaded and verified {vil_path.name} "
        f"({LAYERS} layers / {len(buf)} bytes + {len(enc_expected)} encoder mappings{settings_note}{lo_note})."
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
