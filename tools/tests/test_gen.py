from __future__ import annotations

import struct
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "gen"))
import prefix  # noqa: E402
import resident_statics  # noqa: E402


def make_i386_coff(symbols: list[tuple[str, int, int, int, int]]) -> bytes:
    """Build a minimal i386 COFF32 object with one executable .text section."""
    nsects = 1
    code = b"\xc3" * 16  # ret padding
    sec_raw_ptr = 20 + 40 * nsects
    symtab_off = sec_raw_ptr + len(code)
    strtab = bytearray(4)  # 4-byte length prefix filled below
    sym_bytes = bytearray()
    for name, value, sect, sym_type, sclass in symbols:
        raw = name.encode()
        if len(raw) <= 8:
            name_field = raw.ljust(8, b"\0")
        else:
            off = len(strtab)
            strtab += raw + b"\0"
            name_field = b"\0\0\0\0" + struct.pack("<I", off)
        sym_bytes += struct.pack("<8sIhHBB", name_field, value, sect, sym_type, sclass, 0)
    struct.pack_into("<I", strtab, 0, len(strtab))
    header = struct.pack("<HHIIIHH", 0x014C, nsects, 0, symtab_off, len(symbols), 0, 0)
    section = struct.pack(
        "<8sIIIIIIHHI",
        b".text\0\0\0",
        0,
        0,
        len(code),
        sec_raw_ptr,
        0,
        0,
        0,
        0,
        0x20000020,  # IMAGE_SCN_CNT_CODE | IMAGE_SCN_MEM_EXECUTE
    )
    return header + section + code + bytes(sym_bytes) + bytes(strtab)


class ResidentStaticsTests(unittest.TestCase):
    def test_windows_sym_prefix_and_relative_header_name(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "src" / "exe" / "unit.c"
            src.parent.mkdir(parents=True)
            src.write_text("MATCH static void helper(void) {}\n")

            found = resident_statics.find([("src/exe/unit.c", src)], {"helper": (0x80012340, 0x20)})
            self.assertEqual(len(found), 1)
            self.assertEqual(found[0].unit, "src/exe/unit.c")
            self.assertEqual(found[0].alias, "bof3_static_80012340")

            gen_dir = root / "statics"
            opts = resident_statics.write_headers(found, gen_dir, sym_prefix="_")
            self.assertIn("src/exe/unit.c", opts)
            self.assertEqual(opts["src/exe/unit.c"][0], "-include")

            header = Path(opts["src/exe/unit.c"][1])
            self.assertEqual(header.name, "src_exe_unit.c.h")
            self.assertNotIn(":", header.name)
            text = header.read_text()
            self.assertIn(
                ".globl _bof3_static_80012340\\n\\t.set _bof3_static_80012340, _helper", text
            )

    def test_linux_empty_sym_prefix(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            gen_dir = Path(tmp) / "statics"
            st = resident_statics.Static("src/exe/unit.c", "helper", 0x80012340, 0x20)
            opts = resident_statics.write_headers([st], gen_dir, sym_prefix="")
            text = Path(opts["src/exe/unit.c"][1]).read_text()
            self.assertIn(
                ".globl bof3_static_80012340\\n\\t.set bof3_static_80012340, helper", text
            )

    def test_sanitizes_windows_drive_colon_and_backslashes(self) -> None:
        name = resident_statics.header_filename(r"D:\a\bof3\src\unit.c")
        self.assertNotIn(":", name)
        self.assertNotIn("\\", name)
        self.assertNotIn("/", name)
        self.assertTrue(name.endswith(".h"))

    def test_matches_use_asm_static_marker(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            src = Path(tmp) / "unit.c"
            src.write_text("USE_ASM static void asm_helper(void) {}\n")
            found = resident_statics.find(
                [("src/exe/unit.c", src)], {"asm_helper": (0x80020000, 16)}
            )
            self.assertEqual(len(found), 1)
            self.assertEqual(found[0].alias, "bof3_static_80020000")


class PrefixTests(unittest.TestCase):
    def test_coff_object_symbols_and_single_parse_per_object(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            obj = root / "unit.o"
            obj.write_bytes(
                make_i386_coff(
                    [
                        ("_func_80100000", 0, 1, 0x20, 2),  # external func
                        ("_g_data", 0, 0, 0, 2),  # undefined external ref
                    ]
                )
            )
            header = root / "emi+test+00.image.h"
            header.write_text(
                'IMAGE("emi/test/00", "BIN/TEST.EMI#0", 0x80100000, 0x80100100)\n'
                "FUNC(0x80100000, 0x10, func_80100000)\n"
                "DATA(0x80100080, g_data)\n"
            )
            resident = root / "resident.ld"
            resident.write_text("/* empty */\n")
            out = root / "ov_test_00"

            real_object_symbols = prefix.object_symbols
            with (
                mock.patch.object(prefix, "object_symbols", side_effect=real_object_symbols) as spy,
                mock.patch.object(prefix.subprocess, "run") as run_mock,
            ):
                args = mock.MagicMock(
                    header=header,
                    prefix="ov_test_00__",
                    resident=resident,
                    sdk=None,
                    objcopy="objcopy",
                    ar="ar",
                    cc="C:/msys64/mingw32/bin/ccache.exe;gcc",
                    sym_prefix="_",
                    out=out,
                    objects=[obj],
                )
                prefix.run(args)
                self.assertEqual(spy.call_count, 1)
                self.assertEqual(run_mock.call_count, 1)

            ld = out.with_suffix(".ld").read_text()
            self.assertIn("_ov_test_00__g_data = 0x80100080;", ld)
            self.assertNotIn("func_80100000", ld)


if __name__ == "__main__":
    unittest.main()
