from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "gen"))
import native_gen  # noqa: E402


class NativeGenTests(unittest.TestCase):
    def test_overlay_prefix_headers_prefix_only_defined_symbols(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            src = root / "area000.c"
            src.write_text(
                "extern void ResidentFn(void);\n"
                "static void HelperFn(void) {}\n"
                "AreaLoad g_AreaLoad = {0};\n"
                "MATCH void func_801F2C04(void) { ResidentFn(); HelperFn(); }\n"
            )
            units = [{"image": "emi/world00/area000/13", "file": str(src)}]
            meta = native_gen.write_overlay_prefix_headers(
                units, {"exe/slus_004_22"}, root / "gen", {"printf"}
            )
            self.assertIn("emi/world00/area000/13", meta)
            info = meta["emi/world00/area000/13"]
            self.assertEqual(info["prefix"], "ov_world00_area000_13__")
            self.assertIn("func_801F2C04", info["funcs"])
            self.assertIn("g_AreaLoad", info["vars"])
            self.assertNotIn("ResidentFn", info["funcs"])
            self.assertNotIn("HelperFn", info["funcs"])

            hdr_text = Path(info["header"]).read_text()
            self.assertIn("#define func_801F2C04 ov_world00_area000_13__func_801F2C04", hdr_text)
            self.assertIn("#define g_AreaLoad ov_world00_area000_13__g_AreaLoad", hdr_text)

    def test_resolve_bss_target_arenas_and_grown_subfields(self) -> None:
        self.assertEqual(native_gen._resolve_bss_target(0x80010004), ("bof3_psx_arenas", 0x04))
        self.assertEqual(native_gen._resolve_bss_target(0x1F800044), ("bof3_psx_scratchpad", 0x48))
        self.assertEqual(
            native_gen._resolve_bss_target(0x80146250), ("g_Game", "offsetof(GameState, current)")
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x80147A58),
            ("g_ActorPool", "offsetof(ActorPool, split.party)"),
        )
        self.assertEqual(native_gen._resolve_bss_target(0x80143F00), ("bof3_slus_bss_1", 0x3F00))

    def test_emit_trampoline_void_and_typed(self) -> None:
        void_lines = "\n".join(
            native_gen._emit_trampoline("Menu_DispatchStep", 0x801D1740, "void", "void")
        )
        self.assertIn("void Menu_DispatchStep(void)", void_lines)
        self.assertIn("bof3_resolve_fn(0x801D1740u)", void_lines)

        typed_lines = "\n".join(
            native_gen._emit_trampoline(
                "func_801F2C64", 0x801F2C64, "s32", "s32 entry_x, s32 entry_y"
            )
        )
        self.assertIn("s32 func_801F2C64(s32 a0, s32 a1)", typed_lines)
        self.assertIn("typedef s32 (*Fn)(s32, s32);", typed_lines)


if __name__ == "__main__":
    unittest.main()
