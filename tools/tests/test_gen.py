import importlib.util
import json
import sys
import tempfile
import unittest
from pathlib import Path

TOOLS_DIR = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location("bof3_gen", TOOLS_DIR / "gen.py")
assert SPEC and SPEC.loader
gen = importlib.util.module_from_spec(SPEC)
sys.modules[SPEC.name] = gen
SPEC.loader.exec_module(gen)


class TestDataOnlyGen(unittest.TestCase):
    def test_overlay_prefix_and_alias_asm(self) -> None:
        self.assertEqual(gen.overlay_prefix("emi/world00/area024/14"), "ov_world00_area024_14__")
        asm = "\n".join(gen.format_alias_asm("D_80142CC4", "_g_AreaCellPacketLists + 0x8", 8, "_"))
        self.assertIn(".globl _D_80142CC4", asm)
        self.assertIn(".alt_entry _D_80142CC4", asm)
        self.assertIn(".set _D_80142CC4, _g_AreaCellPacketLists + 0x8", asm)
        zero_asm = "\n".join(gen.format_alias_asm("D_80142CC0", "_g_AreaCellPacketLists", 0, "_"))
        self.assertIn(".globl _D_80142CC0", zero_asm)
        self.assertNotIn(".alt_entry", zero_asm)
        self.assertIn(".set _D_80142CC0, _g_AreaCellPacketLists", zero_asm)

    def test_emit_aliases_invariants_and_deduplicated_anchors(self) -> None:
        specs = [
            gen.AliasSpec("D_801839EC", "D_801839EC", 0),  # self-alias -> dropped
            gen.AliasSpec("D_801839F0", "D_801839EC", 0),  # offset 0 -> no .alt_entry
            gen.AliasSpec("D_801839F4", "D_801839EC", 8),  # non-zero -> .alt_entry on Apple
            gen.AliasSpec("D_801839F4", "D_801839EC", 8),  # duplicate -> dropped
            gen.AliasSpec("D_801839F8", "D_801839EC", 12),  # already defined -> dropped
            gen.AliasSpec("ov_a__D_801F0004", "s_MasterMenuOverlayHeader", 4),
        ]
        out = "\n".join(
            gen.emit_aliases(specs, sym_prefix="_", defined_in_tu=frozenset({"D_801839F8"}))
        )
        self.assertIn("#if defined(__GNUC__) || defined(__clang__)", out)
        self.assertEqual(out.count("bof3_sub_anchor_D_801839EC"), 1)
        self.assertEqual(out.count("bof3_sub_anchor_s_MasterMenuOverlayHeader"), 1)
        self.assertIn("__attribute__((used)) = (const void*)&D_801839EC;", out)
        self.assertIn("__attribute__((used)) = (const void*)&s_MasterMenuOverlayHeader;", out)
        self.assertNotIn(".set _D_801839EC,", out)
        self.assertNotIn(".set _D_801839F8,", out)
        self.assertEqual(out.count(".set _D_801839F4,"), 2)  # Apple + else branch
        self.assertIn('.set _D_801839F0, _D_801839EC\\n"', out)
        self.assertNotIn(".alt_entry _D_801839F0", out)
        self.assertIn(".alt_entry _D_801839F4", out)
        self.assertIn(".alt_entry _ov_a__D_801F0004", out)

    def test_scan_unit_symbols_strips_comments_and_tracks_static_data(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            src = Path(td) / "unit.c"
            src.write_text(
                "/* D_801EFC9C */\n"
                "// D_801EFC9D\n"
                "static u32 D_801839EC[12] = { 1, 2 };\n"
                "static const MasterMenuOverlayHeader s_MasterMenuOverlayHeader = {0};\n"
                "u16 g_PublicTable[4] = {0};\n"
                "static void HelperFn(void) { /* D_801EFCA0 */ }\n"
                "void PublicFn(void) { HelperFn(); }\n"
            )
            syms = gen.scan_unit_symbols(src)
            self.assertNotIn("D_801EFC9C", syms.idents)
            self.assertNotIn("D_801EFC9D", syms.idents)
            self.assertNotIn("D_801EFCA0", syms.idents)
            self.assertIn("D_801839EC", syms.static_vars)
            self.assertIn("s_MasterMenuOverlayHeader", syms.static_vars)
            self.assertIn("g_PublicTable", syms.ext_vars)
            self.assertIn("HelperFn", syms.static_fns)
            self.assertIn("PublicFn", syms.ext_fns)
            self.assertNotIn("HelperFn", syms.ext_fns)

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
            self.assertEqual(gen.load_manifest(root).schema, gen.SCHEMA_V1)

    def test_decl_and_bss_resolution(self) -> None:
        self.assertEqual(
            gen._decl_from_layout(
                "D_80148A50",
                gen.GrownLayout(addr=0x80148A50, size=1376, type="u8[2 * 4 * SS_SEQ_TABSIZ]"),
            ),
            "u8 D_80148A50[2 * 4 * SS_SEQ_TABSIZ];",
        )
        self.assertEqual(
            gen._decl_from_layout(
                "g_GfxBuffers",
                gen.GrownLayout(addr=0x80140000, size=288, type="GfxFrame[2]"),
            ),
            "GfxFrame g_GfxBuffers[2];",
        )
        layouts = {
            "g_AreaCellPacketLists": gen.GrownLayout(
                addr=0x80142CC0,
                size=2688,
                type="AreaCellPacketList[56][6]",
                kind="struct_array",
                dims=(56, 6),
                elem_size=8,
                fields=((0, "head"), (4, "tail")),
            )
        }
        self.assertEqual(
            gen._resolve_bss_target(0x80142CC4, layouts),
            ("g_AreaCellPacketLists", "offsetof(AreaCellPacketList, tail)"),
        )
        self.assertEqual(
            gen._resolve_bss_target(0x80010004, layouts),
            ("bof3_psx_arenas", 4),
        )
        self.assertEqual(
            gen._resolve_bss_target(0x80195810, layouts),
            ("bof3_game_bss", 0x10),
        )

    def test_flat_slot_trampoline(self) -> None:
        lines = "\n".join(
            gen._emit_trampoline("Foo_Step", 0x801F0100, 7, ("s32", "Actor* a, s32 n"))
        )
        self.assertIn("g_OverlaySlots[7]", lines)
        self.assertIn('bof3_unbound_call(0x801F0100u, "Foo_Step")', lines)
        self.assertIn("s32 Foo_Step(void* a0, s32 a1)", lines)

    def test_end_to_end_mini_manifest_with_static_sub_aliases(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            decomp = root / "decomp"
            out = root / "gen"
            (decomp / "exports").mkdir(parents=True)
            (decomp / "include").mkdir()
            (decomp / "src/res").mkdir(parents=True)
            (decomp / "src/ov").mkdir(parents=True)
            (decomp / "src/res/main.c").write_text(
                "static u32 D_801839EC[12] = {0};\n"
                "extern u32 D_801839F4;\n"
                "void Main_Run(void) { (void)D_801839EC[0]; (void)D_801839F4; Ov_Entry(); }\n"
            )
            (decomp / "src/ov/ov.c").write_text(
                "/* D_801F0008 should not leak from comment */\n"
                "static const u32 s_OvHeader[4] = {0};\n"
                "extern u32 D_801F0004;\n"
                "static void Ov_Helper(void) { (void)s_OvHeader[0]; (void)D_801F0004; }\n"
                "void Ov_Entry(void) { Ov_Helper(); }\n"
            )
            manifest = {
                "schema": gen.SCHEMA_V1,
                "sdk_names": [],
                "grown_struct_layouts": {},
                "aliases": {},
                "addr_data_symbols": [],
                "code_trampolines": [[0x801F0010, "Ov_Entry"]],
                "images": [
                    {
                        "id": "exe/slus_004_22",
                        "disc_id": "SLUS_004.22",
                        "load": 0x80010000,
                        "code": [0x80010000, 0x80010100],
                        "funcs": [[0x80010000, 16, "Main_Run"]],
                        "data": [[0x801839EC, "D_801839EC", 48]],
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
                        "funcs": [[0x801F0010, 16, "Ov_Entry"]],
                        "data": [[0x801F0000, "s_OvHeader", 16]],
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
            ov_tu = (out / "overlays/ov_test_ov_00.c").read_text()
            self.assertIn("bof3_sub_anchor_s_OvHeader", ov_tu)
            self.assertIn("ov_test_ov_00__D_801F0004", ov_tu)
            self.assertNotIn("D_801F0008", ov_tu)

            res_wrapper = (out / "sub_aliases/res_main.c").read_text()
            self.assertIn("bof3_sub_anchor_D_801839EC", res_wrapper)
            self.assertIn(".set D_801839F4, D_801839EC + 0x8", res_wrapper)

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

    def test_ptr_array_sub_alias_scales_by_sizeof(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            c = Path(td) / "tables.c"
            c.write_text(
                "extern Callback g_ExternOnly[4];\n"
                "const BundleOpcodeCallback g_BundleOpcodes[7] = {0};\n"
                "const void* const g_ExceptionNames[51] = {0};\n"
                "void (*g_StepHandlers[4])(void) = {0};\n"
                "u8 g_RawBytes[16] = {0};\n"
            )
            syms = gen.scan_unit_symbols(c)
            self.assertIn("g_BundleOpcodes", syms.ptr_arrays)
            self.assertIn("g_ExceptionNames", syms.ptr_arrays)
            self.assertIn("g_StepHandlers", syms.ptr_arrays)
            self.assertNotIn("g_ExternOnly", syms.ptr_arrays)
            self.assertNotIn("g_RawBytes", syms.ptr_arrays)
            self.assertEqual(
                gen._sub_alias_offset("g_BundleOpcodes", 12, syms.ptr_arrays),
                "(3U * sizeof(g_BundleOpcodes[0]))",
            )
            self.assertEqual(gen._sub_alias_offset("g_RawBytes", 12, syms.ptr_arrays), 12)
            self.assertEqual(gen._sub_alias_offset("g_BundleOpcodes", 0, syms.ptr_arrays), 0)

    def test_single_symbol_data_subsegment_emits_sub_aliases(self) -> None:
        with tempfile.TemporaryDirectory() as td:
            root = Path(td)
            decomp = root / "decomp"
            out = root / "gen"
            (decomp / "exports").mkdir(parents=True)
            (decomp / "include").mkdir()
            (decomp / "src/res").mkdir(parents=True)
            (decomp / "src/ov").mkdir(parents=True)
            (decomp / "src/res/main.c").write_text("void Main_Run(void) { Ov_Build(); }\n")
            (decomp / "src/ov/save_card.c").write_text(
                "extern u8 D_801EFE68[];\n"
                "extern u8 D_801EFE94[];\n"
                "void Ov_Build(void) { (void)D_801EFE68[0]; (void)D_801EFE94[0]; }\n"
            )
            (decomp / "src/ov/overlay_data.c").write_text("u8 asset_save_icons[576] = {0};\n")
            manifest = {
                "schema": gen.SCHEMA_V1,
                "sdk_names": [],
                "grown_struct_layouts": {},
                "aliases": {},
                "addr_data_symbols": [],
                "code_trampolines": [[0x801EEC30, "Ov_Build"]],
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
                        "id": "emi/etc/start/09",
                        "disc_id": "BIN/ETC/START.EMI#9",
                        "load": 0x801EEC00,
                        "code": [0x801EEC00, 0x801F0094],
                        "funcs": [[0x801EEC30, 16, "Ov_Build"]],
                        "data": [],
                        "imports": [],
                        "subsegments": [
                            [0x801EEC30, 0x801EFE54, "c", "save_card"],
                            [0x801EFE54, 0x801F0094, ".data", "overlay_data"],
                        ],
                        "units": [
                            {
                                "key": "src/ov/overlay_data.c",
                                "file": "src/ov/overlay_data.c",
                                "includes": ["src"],
                            },
                            {
                                "key": "src/ov/save_card.c",
                                "file": "src/ov/save_card.c",
                                "includes": ["src"],
                            },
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
            ov_tu = (out / "overlays/ov_etc_start_09.c").read_text()
            self.assertIn("#define D_801EFE68 ov_etc_start_09__D_801EFE68", ov_tu)
            self.assertIn("#define D_801EFE94 ov_etc_start_09__D_801EFE94", ov_tu)
            split_data = (out / "overlays/ov_etc_start_09__overlay_data.c").read_text()
            self.assertIn(
                ".set ov_etc_start_09__D_801EFE68, ov_etc_start_09__asset_save_icons + 0x14",
                split_data,
            )
            self.assertIn(
                ".set ov_etc_start_09__D_801EFE94, ov_etc_start_09__asset_save_icons + 0x40",
                split_data,
            )


if __name__ == "__main__":
    unittest.main()
