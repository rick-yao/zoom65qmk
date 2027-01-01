#!/usr/bin/env python3
"""Host tool unit & edge-case tests for load_vial_profile.py, decode_blackbox.py, and flash_and_backup.sh."""

from __future__ import annotations

import importlib.util
import io
import struct
import subprocess
import sys
import tempfile
import zlib
from contextlib import redirect_stdout
from pathlib import Path

REPO = Path(__file__).resolve().parent.parent


def load_module(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def test_load_vial_profile() -> None:
    lvp = load_module("load_vial_profile", REPO / "tools" / "load_vial_profile.py")
    hdr = REPO / "vial-qmk" / "quantum" / "keycodes.h"
    if not hdr.is_file():
        # In CI before `make setup` clones vial-qmk, test pure parser helpers with minimal table
        table = {
            "KC_NO": 0x0000,
            "KC_A": 0x0004,
            "KC_C": 0x0006,
            "KC_ESC": 0x0029,
            "KC_TAB": 0x002B,
            "KC_SPC": 0x002C,
            "KC_CAPS": 0x0039,
            "RM_TOGG": 0x7842,
            "RGB_TOG": 0x7842,
            "QK_MOD_TAP": 0x2000,
            "QK_LAYER_TAP": 0x4000,
            "QK_LAYER_MOD": 0x5000,
            "QK_TO": 0x5200,
            "QK_MOMENTARY": 0x5220,
            "QK_ONE_SHOT_MOD": 0x52A0,
            "QK_TAP_DANCE": 0x5700,
            "QK_MACRO": 0x7700,
            "USER00": 0x7E00,
        }
    else:
        table = lvp.load_qmk_keycodes(REPO)

    # Nested modifiers preserve inner modifier bits
    assert lvp.resolve_keycode("LCTL(LSFT(KC_C))", table) == ((0x03 << 8) | table["KC_C"])
    assert lvp.resolve_keycode("LGUI(LALT(KC_ESC))", table) == ((0x0C << 8) | table["KC_ESC"])
    assert lvp.resolve_keycode("RCS(KC_TAB)", table) == ((0x13 << 8) | table["KC_TAB"])

    # Standard Vial Mod-Tap, Layer-Tap, Layer-Mod, OSM, Tap Dance, Macro, legacy RGB
    assert lvp.resolve_keycode("LCTL_T(KC_CAPS)", table) == (0x2000 | (0x01 << 8) | table["KC_CAPS"])
    assert lvp.resolve_keycode("MT(MOD_LCTL, KC_ESC)", table) == (0x2000 | (0x01 << 8) | table["KC_ESC"])
    assert lvp.resolve_keycode("MT(MOD_LCTL | MOD_LSFT, KC_ESC)", table) == (0x2000 | (0x03 << 8) | table["KC_ESC"])
    assert lvp.resolve_keycode("SFT_T(KC_SPC)", table) == (0x2000 | (0x02 << 8) | table["KC_SPC"])
    assert lvp.resolve_keycode("CTL_T(KC_ESC)", table) == (0x2000 | (0x01 << 8) | table["KC_ESC"])
    assert lvp.resolve_keycode("GUI_T(KC_TAB)", table) == (0x2000 | (0x08 << 8) | table["KC_TAB"])
    assert lvp.resolve_keycode("LT(1, KC_SPC)", table) == (0x4000 | (1 << 8) | table["KC_SPC"])
    assert lvp.resolve_keycode("LT2(KC_ESC)", table) == (0x4000 | (2 << 8) | table["KC_ESC"])
    assert lvp.resolve_keycode("LM(1, MOD_LALT)", table) == (0x5000 | (1 << 5) | 0x04)
    assert lvp.resolve_keycode("OSM(MOD_LSFT)", table) == (0x52A0 | 0x02)
    assert lvp.resolve_keycode("TD(0)", table) == 0x5700
    assert lvp.resolve_keycode("TD(15)", table) == 0x570F
    assert lvp.resolve_keycode("M0", table) == 0x7700
    assert lvp.resolve_keycode("M15", table) == 0x770F
    assert lvp.resolve_keycode("RGB_TOG", table) == table["RM_TOGG"]
    assert lvp.resolve_keycode(-1, table) == 0

    # QMK Settings encoding & decoding (including 1-byte bitsetting replies with echoed qsid_lo in byte 2)
    pkt22, val22 = lvp.encode_qmk_setting(22, 1)
    assert val22 == 1 and pkt22[:5] == bytes([0xFE, 0x0B, 22, 0, 1]) and len(pkt22) == 32
    assert lvp.decode_qmk_setting(22, bytes([0x00, 0x01, 0x16, 0x00]).ljust(32, b"\x00")) == (0, 1)
    assert lvp.decode_qmk_setting(22, bytes([0x00, 0x00, 0x16, 0x00]).ljust(32, b"\x00")) == (0, 0)

    pkt25, val25 = lvp.encode_qmk_setting(25, 0)
    assert val25 == 0 and pkt25[:6] == bytes([0xFE, 0x0B, 25, 0, 0, 0]) and len(pkt25) == 32
    assert lvp.decode_qmk_setting(25, bytes([0x00, 0xC8, 0x00, 0x00]).ljust(32, b"\x00")) == (0, 200)

    pkt19, val19 = lvp.encode_qmk_setting(19, 80)
    assert val19 == 80 and pkt19[:6] == bytes([0xFE, 0x0B, 19, 0, 80, 0])
    assert lvp.decode_qmk_setting(19, bytes([0x00, 0x50, 0x00, 0x00]).ljust(32, b"\x00")) == (0, 80)

    pkt21, val21 = lvp.encode_qmk_setting(21, 12)
    assert val21 == 12 and pkt21[:8] == bytes([0xFE, 0x0B, 21, 0, 12, 0, 0, 0])
    assert lvp.decode_qmk_setting(21, bytes([0x00, 0x0C, 0x00, 0x00, 0x00]).ljust(32, b"\x00")) == (0, 12)

    # Mixing left + right modifiers in 16-bit keycode must raise ValueError
    try:
        lvp.resolve_keycode("LCTL(RSFT(KC_A))", table)
        raise AssertionError("Expected ValueError for mixed L/R modifiers")
    except ValueError:
        pass


def test_decode_blackbox() -> None:
    dbb = load_module("decode_blackbox", REPO / "tools" / "decode_blackbox.py")

    def make_store(version: int, ev_id: int = 0x0F, arg0: int = 1, arg1: int = 0x4F4B) -> bytes:
        hdr = struct.pack(
            "<IHHIIHHIIIIIIIIIII",
            0x5A363542, version, 0, 1, 1, 1, 1,
            0, 0, 0, 0, 0, 0, 0, 0, 0,
            0, 0,
        )
        entry = struct.pack("<IBBH", 1234, ev_id, arg0, arg1)
        raw = hdr + entry + b"\x00" * (1024 - len(hdr) - len(entry))
        crc = zlib.crc32(raw[:56] + b"\x00\x00\x00\x00" + raw[60:]) & 0xFFFFFFFF
        return raw[:56] + struct.pack("<I", crc) + raw[60:]

    # Valid v1 store with BB_EVT_BT_RX_UNKNOWN (0x0F) decodes cleanly
    buf = io.StringIO()
    with redirect_stdout(buf):
        assert dbb.decode_bytes(make_store(1), None) == 0
    assert "BT_RX_UNKNOWN" in buf.getvalue()
    assert "'OK'" in buf.getvalue()

    # Unsupported version MUST return non-zero exit code even when CRC matches
    buf = io.StringIO()
    with redirect_stdout(buf):
        assert dbb.decode_bytes(make_store(99), None) == 1


def test_flash_and_backup_restore_validation() -> None:
    script = REPO / "tools" / "flash_and_backup.sh"
    with tempfile.NamedTemporaryFile(suffix=".bin") as tmp:
        # 128 KB all-zero file MUST be rejected before touching dfu-util
        Path(tmp.name).write_bytes(b"\x00" * 131072)
        res = subprocess.run(
            ["bash", str(script), "restore", tmp.name],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        assert res.returncode != 0
        assert "Refusing restore" in res.stderr

        # Valid vector table but blank 0x1E400 UID region MUST ALSO be rejected
        img = bytearray(b"\xFF" * 131072)
        struct.pack_into("<II", img, 0, 0x20000400, 0x08000259)
        Path(tmp.name).write_bytes(bytes(img))
        res2 = subprocess.run(
            ["bash", str(script), "restore", tmp.name],
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            text=True,
        )
        assert res2.returncode != 0
        assert "factory UID region" in res2.stderr


def test_update_keyboard_cli() -> None:
    script = REPO / "tools" / "update_keyboard.sh"
    res_syntax = subprocess.run(
        ["bash", "-n", str(script)],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert res_syntax.returncode == 0, res_syntax.stderr

    res_help = subprocess.run(
        ["bash", str(script), "--help"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert res_help.returncode == 0
    assert "--build" in res_help.stdout and "--profile" in res_help.stdout

    res_missing = subprocess.run(
        ["bash", str(script), "--profile", "/nonexistent/does_not_exist.vil"],
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
        text=True,
    )
    assert res_missing.returncode != 0
    assert "Profile file not found" in res_missing.stderr


def main() -> int:
    test_load_vial_profile()
    test_decode_blackbox()
    test_flash_and_backup_restore_validation()
    test_update_keyboard_cli()
    print("test_tools: ALL TESTS PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
