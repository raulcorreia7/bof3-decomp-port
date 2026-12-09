import importlib.util
import json
import tempfile
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("bof3_gen", TOOLS_DIR / "gen.py")
assert SPEC and SPEC.loader
gen = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(gen)


class TestDataOnlyGen(unittest.TestCase):
    def test_overlay_prefix_and_alias_asm(self) -> None:
        self.assertEqual(gen.overlay_prefix("emi/world00/area024/14"), "ov_world00_area024_14__")
        asm = "\n".join(gen.format_alias_asm("D_80142CC4", "g_AreaCellPacketLists + 0x8", 8, "_"))
        self.assertIn(".globl _D_80142CC4", asm)
        self.assertIn(".alt_entry _D_80142CC4", asm)
        self.assertIn(".set _D_80142CC4, g_AreaCellPacketLists + 0x8", asm)
        zero_asm = "\n".join(gen.format_alias_asm("D_80142CC0", "g_AreaCellPacketLists", 0, "_"))
        self.assertIn(".globl _D_80142CC0", zero_asm)
        self.assertNotIn(".alt_entry", zero_asm)
        self.assertIn(".set _D_80142CC0, g_AreaCellPacketLists", zero_asm)

    def test_load_manifest_schema_guard(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            (root / "exports").mkdir()
            (root / "exports" / "port_manifest.json").write_text(json.dumps({"schema": "bad/v0"}))
            with self.assertRaises(SystemExit):
                gen.load_manifest(root)
            (root / "exports" / "port_manifest.json").write_text(
                json.dumps({"schema": gen.SCHEMA_V1, "images": []})
            )
            self.assertEqual(gen.load_manifest(root)["schema"], gen.SCHEMA_V1)

    def test_decl_and_bss_resolution(self) -> None:
        self.assertEqual(
            gen._decl_from_layout("D_80148A50", {"type": "u8[2 * 4 * SS_SEQ_TABSIZ]"}),
            "u8 D_80148A50[SND_SEQ_STATE_SIZE];",
        )
        self.assertEqual(
            gen._decl_from_layout("g_GfxBuffers", {"type": "GfxFrame[2]"}),
            "GfxFrame g_GfxBuffers[2];",
        )
        layouts = {
            "g_AreaCellPacketLists": {
                "addr": 0x80142CC0,
                "size": 2688,
                "kind": "struct_array",
                "dims": [56, 6],
                "elem_size": 8,
                "fields": [[0, "head"], [4, "tail"]],
                "type": "AreaCellPacketList[56][6]",
            }
        }
        self.assertEqual(
            gen._resolve_bss_target(0x80142CC4, layouts, {}),
            ("g_AreaCellPacketLists", "offsetof(AreaCellPacketList, tail)"),
        )
        self.assertEqual(
            gen._resolve_bss_target(0x80010004, layouts, {}),
            ("bof3_psx_arenas", 4),
        )
        self.assertEqual(
            gen._resolve_bss_target(0x80195810, layouts, {}),
            ("bof3_game_bss", 0x10),
        )

    def test_flat_slot_trampoline(self) -> None:
        lines = "\n".join(
            gen._emit_trampoline("Foo_Step", 0x801F0100, 7, ("s32", "Actor* a, s32 n"))
        )
        self.assertIn("g_OverlaySlots[7]", lines)
        self.assertIn('bof3_unbound_call(0x801F0100u, "Foo_Step")', lines)
        self.assertIn("s32 Foo_Step(void* a0, s32 a1)", lines)

    def test_end_to_end_mini_manifest(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            decomp = root / "decomp"
            out = root / "gen"
            (decomp / "exports").mkdir(parents=True)
            (decomp / "include").mkdir()
            (decomp / "src/res").mkdir(parents=True)
            (decomp / "src/ov").mkdir(parents=True)
            (decomp / "src/res/main.c").write_text("void Main_Run(void) { Ov_Entry(); }\n")
            (decomp / "src/ov/ov.c").write_text(
                "static void Ov_Helper(void) {}\nvoid Ov_Entry(void) { Ov_Helper(); }\n"
            )
            manifest = {
                "schema": gen.SCHEMA_V1,
                "sdk_names": [],
                "grown_struct_layouts": {},
                "aliases": {},
                "addr_data_symbols": [],
                "code_trampolines": [[0x801F0000, "Ov_Entry"]],
                "images": [
                    {
                        "id": "exe/slus_004_22",
                        "disc_id": "SLUS_004.22",
                        "load": 0x80010000,
                        "code": [0x80010000, 0x80010100],
                        "funcs": [[0x80010000, 16, "Main_Run"]],
                        "data": [],
                        "imports": [],
                        "units": [
                            {"key": "src/res/main.c", "file": "src/res/main.c", "includes": ["src"]}
                        ],
                    },
                    {
                        "id": "emi/test/ov/00",
                        "disc_id": "BIN/TEST.EMI#0",
                        "load": 0x801F0000,
                        "code": [0x801F0000, 0x801F0100],
                        "funcs": [[0x801F0000, 16, "Ov_Entry"]],
                        "data": [],
                        "imports": [],
                        "units": [
                            {"key": "src/ov/ov.c", "file": "src/ov/ov.c", "includes": ["src"]}
                        ],
                    },
                ],
            }
            (decomp / "exports/port_manifest.json").write_text(json.dumps(manifest))

            rc = gen.main(
                [
                    "image",
                    "units",
                    "--decomp",
                    str(decomp),
                    "--image",
                    "exe/slus_004_22",
                    "--gen",
                    str(out),
                    "--overlays",
                ]
            )
            self.assertEqual(rc, 0)
            self.assertTrue((out / "overlays/ov_test_ov_00.c").is_file())
            rc = gen.main(
                [
                    "image",
                    "native",
                    "--decomp",
                    str(decomp),
                    "--image",
                    "exe/slus_004_22",
                    "--gen",
                    str(out),
                ]
            )
            self.assertEqual(rc, 0)
            tramps = (out / "overlay_trampolines.c").read_text()
            self.assertIn("g_OverlaySlots[1]", tramps)
            self.assertIn("void Ov_Entry(void)", tramps)
            inl = (out / "overlays.inl").read_text()
            self.assertIn("&g_OverlaySlots[0]", inl)
            self.assertIn("ov_test_ov_00__Ov_Entry", inl)

    def test_compare_ppm(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            a = Path(td) / "a.ppm"
            b = Path(td) / "b.ppm"
            body = b"P6\n1024 512\n255\n" + bytes(1024 * 512 * 3)
            a.write_bytes(body)
            b.write_bytes(body)
            self.assertEqual(
                gen.main(["compare", str(a), str(b), "--rect", "0,0,16,16", "--min", "1.0"]), 0
            )


if __name__ == "__main__":
    unittest.main()
