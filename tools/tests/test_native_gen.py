from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "gen"))
import check_symbols  # noqa: E402
import image as gen_image  # noqa: E402
import native_gen  # noqa: E402
import units as gen_units  # noqa: E402


class SubAliasBoundsTests(unittest.TestCase):
    def test_parse_splat_subsegments_list_and_dict_entries(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            splat = Path(tmp) / "splat.yaml"
            splat.write_text(
                "segments:\n"
                "  - name: main\n"
                "    type: code\n"
                "    start: 0x0\n"
                "    vram: 0x801F2C00\n"
                "    subsegments:\n"
                "      - [0x0, .rodata, area041_13]\n"
                "      - [0x4, c, area041_13]\n"
                "  - name: data\n"
                "    type: code\n"
                "    start: 0x16C8\n"
                "    vram: 0x801F42C8\n"
                "    subsegments:\n"
                "      - [0x16C8, .data, overlay_data_1]\n"
                "      - {start: 0x16DC, type: data, name: tail, linker_section_order: .data}\n"
                "  - [0x16E0]\n"
            )
            subs = native_gen.parse_splat_subsegments(splat)
            self.assertEqual(
                subs,
                [
                    (0x801F2C00, 0x801F2C04, ".rodata", "area041_13"),
                    (0x801F2C04, 0x801F42C8, "c", "area041_13"),
                    (0x801F42C8, 0x801F42DC, ".data", "overlay_data_1"),
                    (0x801F42DC, 0x801F42E0, ".data", "tail"),
                ],
            )

    def test_manifest_ptr_aliases_emission(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            decomp = root / "decomp"
            (decomp / "src").mkdir(parents=True)
            (decomp / "include").mkdir(parents=True)
            res_c = decomp / "src" / "res_table.c"
            res_c.write_text(
                "typedef void (*StepFn)(void);\nStepFn g_ResHandlers[4] = {0, 0, 0, 0};\n"
            )
            ov_a_c = decomp / "src" / "ov_a.c"
            ov_a_c.write_text(
                "typedef void (*StepFn)(void);\n"
                "StepFn g_SharedHandlers[5] = {0, 0, 0, 0, 0};\n"
                "StepFn g_UniqueHandlers[3] = {0, 0, 0};\n"
                "static StepFn s_LocalHandlers[4] = {0, 0, 0, 0};\n"
            )
            ov_b_c = decomp / "src" / "ov_b.c"
            ov_b_c.write_text(
                "typedef void (*StepFn)(void);\nStepFn g_SharedHandlers[2] = {0, 0};\n"
            )
            manifest = {
                "schema": "test.port-manifest/v1",
                "sdk_names": [],
                "images": [
                    {
                        "id": "exe/main",
                        "disc_id": "MAIN.EXE",
                        "load": 0x80010000,
                        "code": [0x80010000, 0x80011000],
                        "funcs": [],
                        "data": [
                            [0x80010800, "g_ResHandlers", 16],
                            [0x80010808, "g_ResSubHandlers", 0],
                        ],
                        "imports": [],
                        "subsegments": [[0x80010800, 0x80010810, ".data", "res_table"]],
                        "ptr_aliases": [[0x80010808, "g_ResSubHandlers", "g_ResHandlers", 2]],
                        "units": [{"key": "src/res_table.c", "file": "src/res_table.c"}],
                    },
                    {
                        "id": "emi/zone/stage_a/00",
                        "disc_id": "ZONE/STAGE_A.EMI#0",
                        "load": 0x801D0000,
                        "code": [0x801D0000, 0x801D1000],
                        "funcs": [],
                        "data": [
                            [0x801D0800, "g_SharedHandlers", 20],
                            [0x801D080C, "g_SharedSubHandlers", 0],
                            [0x801D0900, "g_UniqueHandlers", 12],
                            [0x801D0904, "g_UniqueSubHandlers", 0],
                            [0x801D0A00, "s_LocalHandlers", 16],
                            [0x801D0A08, "g_LocalSubHandlers", 0],
                        ],
                        "imports": [],
                        "subsegments": [[0x801D0800, 0x801D0A10, ".data", "ov_a"]],
                        "ptr_aliases": [
                            [0x801D080C, "g_SharedSubHandlers", "g_SharedHandlers", 3],
                            [0x801D0904, "g_UniqueSubHandlers", "g_UniqueHandlers", 1],
                            [0x801D0A08, "g_LocalSubHandlers", "s_LocalHandlers", 2],
                        ],
                        "units": [{"key": "src/ov_a.c", "file": "src/ov_a.c"}],
                    },
                    {
                        "id": "emi/zone/stage_b/00",
                        "disc_id": "ZONE/STAGE_B.EMI#0",
                        "load": 0x801D0000,
                        "code": [0x801D0000, 0x801D1000],
                        "funcs": [],
                        "data": [[0x801D0800, "g_SharedHandlers", 8]],
                        "imports": [],
                        "subsegments": [[0x801D0800, 0x801D0808, ".data", "ov_b"]],
                        "ptr_aliases": [],
                        "units": [{"key": "src/ov_b.c", "file": "src/ov_b.c"}],
                    },
                ],
            }
            (decomp / "exports").mkdir(parents=True)
            (decomp / "exports" / "port_manifest.json").write_text(json.dumps(manifest))

            gen_dir = root / "gen"
            all_units = gen_units.load_units(decomp)
            gen_units.emit_images(decomp, gen_dir / "images")
            res_set = {"exe/main"}
            sdk: set[str] = set()
            ov_meta = native_gen.write_overlay_prefix_headers(
                all_units, res_set, gen_dir, sdk, decomp / "src"
            )
            file_overrides = native_gen.write_static_fn_wrappers(
                all_units, res_set, gen_dir, ov_meta, sdk, decomp / "src", decomp=decomp
            )
            native_gen.write_if_changed(
                gen_dir / "ov_meta.json", json.dumps(ov_meta, sort_keys=True) + "\n"
            )
            meta = native_gen.write_sub_alias_wrappers(
                decomp, all_units, res_set, gen_dir, sdk, file_overrides
            )

            self.assertEqual(meta["g_ResSubHandlers"]["parent"], "g_ResHandlers")
            self.assertEqual(meta["g_ResSubHandlers"]["offset"], 8)
            self.assertEqual(
                meta["g_SharedSubHandlers"]["parent"], "ov_zone_stage_a_00__g_SharedHandlers"
            )
            self.assertEqual(meta["g_SharedSubHandlers"]["offset"], 12)
            self.assertEqual(meta["g_UniqueSubHandlers"]["parent"], "g_UniqueHandlers")
            self.assertEqual(meta["g_UniqueSubHandlers"]["offset"], 4)
            self.assertEqual(meta["g_LocalSubHandlers"]["parent"], "s_LocalHandlers")
            self.assertEqual(meta["g_LocalSubHandlers"]["offset"], 8)
            self.assertTrue(meta["g_LocalSubHandlers"]["static"])

            res_wrap = Path(file_overrides[res_c.as_posix()]).read_text()
            self.assertIn(
                "#if (defined(__SIZEOF_POINTER__) && __SIZEOF_POINTER__ == 8) || defined(_WIN64)",
                res_wrap,
            )
            self.assertIn(".set g_ResSubHandlers, g_ResHandlers + 0x10", res_wrap)
            self.assertIn(".set g_ResSubHandlers, g_ResHandlers + 0x8", res_wrap)
            ov_a_wrap = Path(file_overrides[ov_a_c.as_posix()]).read_text()
            self.assertIn(
                ".set g_SharedSubHandlers, ov_zone_stage_a_00__g_SharedHandlers + 0x18", ov_a_wrap
            )
            self.assertIn(
                ".set g_SharedSubHandlers, ov_zone_stage_a_00__g_SharedHandlers + 0xC", ov_a_wrap
            )
            self.assertIn(".set g_UniqueSubHandlers, g_UniqueHandlers + 0x8", ov_a_wrap)
            self.assertIn(".set g_UniqueSubHandlers, g_UniqueHandlers + 0x4", ov_a_wrap)
            self.assertIn("__bof3_keep_s_LocalHandlers", ov_a_wrap)
            self.assertIn(".set g_LocalSubHandlers, s_LocalHandlers + 0x10", ov_a_wrap)
            self.assertIn(".set g_LocalSubHandlers, s_LocalHandlers + 0x8", ov_a_wrap)

    def test_overlay_sub_alias_isolation_and_bss_fallback(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            decomp = root / "decomp"
            (decomp / "src").mkdir(parents=True)
            (decomp / "include").mkdir(parents=True)
            res_c = decomp / "src" / "res.c"
            res_c.write_text(
                "extern unsigned char D_80010804;\nunsigned char g_ResBuf[16] = {0};\nunsigned char res_use(void) { return D_80010804; }\n"
            )
            ov_a_c = decomp / "src" / "ov_a.c"
            ov_a_c.write_text(
                "extern char D_801D0DE0[];\n"
                "extern unsigned char g_SharedModeHandlers[];\n"
                "extern unsigned char g_UniqueSharedTable[];\n"
                'char g_MenuClockFormat[12] = "%02d";\n'
                "/* D_801D0E20 */\n"
                'char g_CommentOnlyBuf[12] = "%2d";\n'
                "unsigned char g_ModeBlobA[16] = {0};\n"
                "unsigned char g_SharedBlob[16] = {0};\n"
                "int use_a(void) { return D_801D0DE0[0] + g_SharedModeHandlers[0] + g_UniqueSharedTable[0]; }\n"
            )
            ov_b_c = decomp / "src" / "ov_b.c"
            ov_b_c.write_text(
                "extern char D_801D0DE0[];\n"
                "extern unsigned char g_SharedModeHandlers[];\n"
                "extern unsigned char g_UniqueSharedTable[];\n"
                'static char s_ConfigLabel[12] = "Msg Speed";\n'
                "unsigned char g_ModeBlobB[16] = {0};\n"
                "int use_b(void) { return D_801D0DE0[0] + g_SharedModeHandlers[0] + g_UniqueSharedTable[0]; }\n"
            )
            ov_c_c = decomp / "src" / "ov_c.c"
            ov_c_c.write_text(
                "extern char D_801D0DE0[];\n"
                "extern unsigned char D_801D0E20[];\n"
                "int use_c(void) { return D_801D0DE0[0] + D_801D0E20[0]; }\n"
            )
            manifest = {
                "schema": "test.port-manifest/v1",
                "sdk_names": [],
                "images": [
                    {
                        "id": "exe/main",
                        "disc_id": "MAIN.EXE",
                        "load": 0x80010000,
                        "code": [0x80010000, 0x80011000],
                        "funcs": [[0x80010100, 0x20, "res_use"]],
                        "data": [
                            [0x80010800, "g_ResBuf", 16],
                            [0x80010804, "D_80010804", 0],
                        ],
                        "imports": [],
                        "subsegments": [[0x80010800, 0x80010810, ".data", "res"]],
                        "ptr_aliases": [],
                        "units": [{"key": "src/res.c", "file": "src/res.c"}],
                    },
                    {
                        "id": "emi/zone/menu_a/00",
                        "disc_id": "ZONE/MENU_A.EMI#0",
                        "load": 0x801D0000,
                        "code": [0x801D0000, 0x801D2000],
                        "funcs": [[0x801D0100, 0x20, "use_a"]],
                        "data": [
                            [0x801D0DE0, "g_MenuClockFormat", 12],
                            [0x801D0DE0, "D_801D0DE0", 0],
                            [0x801D0E20, "g_CommentOnlyBuf", 12],
                            [0x801D0F00, "g_ModeBlobA", 16],
                            [0x801D0F04, "g_SharedModeHandlers", 0],
                            [0x801D0F40, "g_SharedBlob", 16],
                            [0x801D0F48, "g_UniqueSharedTable", 0],
                        ],
                        "imports": [],
                        "subsegments": [[0x801D0DE0, 0x801D0F60, ".data", "ov_a"]],
                        "ptr_aliases": [],
                        "units": [{"key": "src/ov_a.c", "file": "src/ov_a.c"}],
                    },
                    {
                        "id": "emi/zone/menu_b/00",
                        "disc_id": "ZONE/MENU_B.EMI#0",
                        "load": 0x801D0000,
                        "code": [0x801D0000, 0x801D2000],
                        "funcs": [[0x801D0100, 0x20, "use_b"]],
                        "data": [
                            [0x801D0DE0, "s_ConfigLabel", 12],
                            [0x801D0DE0, "D_801D0DE0", 0],
                            [0x801D0F00, "g_ModeBlobB", 16],
                            [0x801D0F08, "g_SharedModeHandlers", 0],
                        ],
                        "imports": [],
                        "subsegments": [[0x801D0DE0, 0x801D0F20, ".data", "ov_b"]],
                        "ptr_aliases": [],
                        "units": [{"key": "src/ov_b.c", "file": "src/ov_b.c"}],
                    },
                    {
                        "id": "emi/zone/menu_c/00",
                        "disc_id": "ZONE/MENU_C.EMI#0",
                        "load": 0x801D0000,
                        "code": [0x801D0000, 0x801D2000],
                        "funcs": [[0x801D0100, 0x20, "use_c"]],
                        "data": [],
                        "imports": [],
                        "subsegments": [],
                        "ptr_aliases": [],
                        "units": [{"key": "src/ov_c.c", "file": "src/ov_c.c"}],
                    },
                ],
            }
            (decomp / "exports").mkdir(parents=True)
            (decomp / "exports" / "port_manifest.json").write_text(json.dumps(manifest))

            gen_dir = root / "gen"
            all_units = gen_units.load_units(decomp)
            gen_units.emit_images(decomp, gen_dir / "images")
            res_set = {"exe/main"}
            sdk: set[str] = set()
            ov_meta = native_gen.write_overlay_prefix_headers(
                all_units, res_set, gen_dir, sdk, decomp / "src", write_files=False
            )
            file_overrides = native_gen.write_static_fn_wrappers(
                all_units, res_set, gen_dir, ov_meta, sdk, decomp / "src", decomp=decomp
            )
            native_gen.write_if_changed(
                gen_dir / "ov_meta.json", json.dumps(ov_meta, sort_keys=True) + "\n"
            )
            meta = native_gen.write_sub_alias_wrappers(
                decomp, all_units, res_set, gen_dir, sdk, file_overrides, ov_meta=ov_meta
            )

            # Resident sub-alias remains unprefixed.
            self.assertIn("D_80010804", meta)
            self.assertEqual(meta["D_80010804"]["parent"], "g_ResBuf")
            self.assertEqual(meta["D_80010804"]["offset"], 4)

            # Both overlays get distinct prefixed D_801D0DE0 and g_SharedModeHandlers symbols.
            self.assertNotIn("D_801D0DE0", meta)
            self.assertNotIn("g_SharedModeHandlers", meta)
            self.assertIn("ov_zone_menu_a_00__D_801D0DE0", meta)
            self.assertIn("ov_zone_menu_b_00__D_801D0DE0", meta)
            self.assertEqual(meta["ov_zone_menu_a_00__D_801D0DE0"]["parent"], "g_MenuClockFormat")
            self.assertEqual(meta["ov_zone_menu_b_00__D_801D0DE0"]["parent"], "s_ConfigLabel")
            self.assertIn("ov_zone_menu_a_00__g_SharedModeHandlers", meta)
            self.assertIn("ov_zone_menu_b_00__g_SharedModeHandlers", meta)
            self.assertEqual(meta["ov_zone_menu_a_00__g_SharedModeHandlers"]["offset"], 4)
            self.assertEqual(meta["ov_zone_menu_b_00__g_SharedModeHandlers"]["offset"], 8)

            # Comment-only /* D_801D0E20 */ in menu_a must not synthesize a sub-alias.
            self.assertNotIn("D_801D0E20", meta)
            self.assertNotIn("ov_zone_menu_a_00__D_801D0E20", meta)

            # Single-owner named overlay sub-alias stays unprefixed for cross-overlay sharing.
            self.assertIn("g_UniqueSharedTable", meta)
            self.assertEqual(meta["g_UniqueSharedTable"]["parent"], "g_SharedBlob")
            self.assertEqual(meta["g_UniqueSharedTable"]["offset"], 8)

            # Overlay prefix headers receive guarded #define entries for prefixed sub-aliases.
            hdr_a = Path(ov_meta["emi/zone/menu_a/00"]["header"]).read_text()
            self.assertIn(
                "#ifndef D_801D0DE0\n#define D_801D0DE0 ov_zone_menu_a_00__D_801D0DE0\n#endif",
                hdr_a,
            )
            self.assertIn(
                "#ifndef g_SharedModeHandlers\n"
                "#define g_SharedModeHandlers ov_zone_menu_a_00__g_SharedModeHandlers\n"
                "#endif",
                hdr_a,
            )
            self.assertNotIn("g_UniqueSharedTable", hdr_a)

            hdr_b = Path(ov_meta["emi/zone/menu_b/00"]["header"]).read_text()
            self.assertIn(
                "#ifndef D_801D0DE0\n#define D_801D0DE0 ov_zone_menu_b_00__D_801D0DE0\n#endif",
                hdr_b,
            )
            self.assertIn(
                "#ifndef g_SharedModeHandlers\n"
                "#define g_SharedModeHandlers ov_zone_menu_b_00__g_SharedModeHandlers\n"
                "#endif",
                hdr_b,
            )

            # Wrapper .c files emit prefixed global symbols for overlay-prefixed sub-aliases.
            wrap_a = Path(file_overrides[ov_a_c.as_posix()]).read_text()
            self.assertIn(
                ".globl ov_zone_menu_a_00__D_801D0DE0\\n.set ov_zone_menu_a_00__D_801D0DE0, g_MenuClockFormat",
                wrap_a,
            )
            wrap_b = Path(file_overrides[ov_b_c.as_posix()]).read_text()
            self.assertIn(
                ".globl ov_zone_menu_b_00__D_801D0DE0\\n.set ov_zone_menu_b_00__D_801D0DE0, s_ConfigLabel",
                wrap_b,
            )

            # resident_bss.c still emits bof3_overlay_bss fallbacks for unprefixed D_801D0DE0/D_801D0E20
            # (so menu_c resolves them into bof3_overlay_bss), while not duplicating g_UniqueSharedTable.
            sub_syms = set(json.loads((gen_dir / "sub_alias_syms.json").read_text()))
            self.assertNotIn("D_801D0DE0", sub_syms)
            self.assertNotIn("D_801D0E20", sub_syms)
            self.assertIn("g_UniqueSharedTable", sub_syms)
            native_gen.generate_native_sources(decomp, gen_dir, ["exe/main"], sdk, all_units)
            rbss = (gen_dir / "resident_bss.c").read_text()
            self.assertIn(".set D_801D0DE0, bof3_overlay_bss + 0x29E0", rbss)
            self.assertIn(".set D_801D0E20, bof3_overlay_bss + 0x2A20", rbss)
            self.assertNotIn(".set g_UniqueSharedTable,", rbss)

    def test_repo_sub_aliases_bounds_and_wrapper_ordering(self) -> None:
        decomp = ROOT / "third_party" / "bof3-decomp"
        manifest_path = decomp / "exports" / "port_manifest.json"
        if not manifest_path.is_file():
            self.skipTest("third_party/bof3-decomp exports/port_manifest.json not present")

        with tempfile.TemporaryDirectory() as tmp:
            gen_dir = Path(tmp)
            all_units = [
                u
                for u in gen_units.load_units(decomp)
                if not u["key"].startswith(gen_image.SDK_UNITS) and u["image"] != "exe/logo"
            ]
            gen_units.emit_images(decomp, gen_dir / "images")
            sdk = gen_image.sdk_names(decomp)
            res_set = {"exe/slus_004_22", "emi/etc/game/00"}

            ov_meta = native_gen.write_overlay_prefix_headers(
                all_units, res_set, gen_dir, sdk, decomp / "src"
            )
            file_overrides = native_gen.write_static_fn_wrappers(
                all_units, res_set, gen_dir, ov_meta, sdk, decomp / "src"
            )
            native_gen.write_if_changed(
                gen_dir / "ov_meta.json", json.dumps(ov_meta, sort_keys=True) + "\n"
            )
            meta = native_gen.write_sub_alias_wrappers(
                decomp,
                all_units,
                res_set,
                gen_dir,
                sdk,
                file_overrides,
                port_src=ROOT / "src",
                ov_meta=ov_meta,
            )

            # 1. Zero jtbl_* symbols emitted as sub-aliases.
            jtbl_syms = [
                s
                for s, info in meta.items()
                if s.startswith("jtbl_") or info.get("symbol", "").startswith("jtbl_")
            ]
            self.assertEqual(jtbl_syms, [])

            # 2. Lifted overlay_data*.c single-definition symbols resolve to exact offset 0
            #    with per-overlay prefixes (never colliding globally across overlays).
            area041_d = "ov_world01_area041_13__D_801F42C8"
            self.assertIn(area041_d, meta)
            self.assertNotIn("D_801F42C8", meta)
            self.assertEqual(meta[area041_d]["image"], "emi/world01/area041/13")
            self.assertEqual(meta[area041_d]["parent"], "area041_13_payload")
            self.assertEqual(meta[area041_d]["offset"], 0)

            magic216_d = "ov_bmagic_magic216_00__D_801EF078"
            self.assertIn(magic216_d, meta)
            self.assertNotIn("D_801EF078", meta)
            self.assertEqual(meta[magic216_d]["image"], "emi/bmagic/magic216/00")
            self.assertEqual(meta[magic216_d]["parent"], "func_801EF078")
            self.assertEqual(meta[magic216_d]["offset"], 0)

            # 2b. Address-stamped static s_gap_<HEX> arrays own their own spans instead of
            #     spilling past the preceding typed struct/array (area189_13).
            area189_d1 = "ov_world04_area189_13__D_801F6389"
            area189_d2 = "ov_world04_area189_13__D_801F638A"
            self.assertIn(area189_d1, meta)
            self.assertEqual(meta[area189_d1]["parent"], "ov_world04_area189_13__D_801F6388")
            self.assertEqual(meta[area189_d1]["offset"], 1)
            self.assertIn(area189_d2, meta)
            self.assertEqual(meta[area189_d2]["parent"], "ov_world04_area189_13__D_801F6388")
            self.assertEqual(meta[area189_d2]["offset"], 2)

            # 3. commu03/06 D_801D1940 resolves inside s_gap_801D1918[44] at exact offset 0x28
            #    with its overlay prefix and a guarded #define in its prefix header.
            commu03_d = "ov_etc_commu03_06__D_801D1940"
            self.assertIn(commu03_d, meta)
            self.assertNotIn("D_801D1940", meta)
            self.assertEqual(meta[commu03_d]["image"], "emi/etc/commu03/06")
            self.assertEqual(meta[commu03_d]["parent"], "ov_etc_commu03_06__D_801D1918")
            self.assertEqual(meta[commu03_d]["offset"], 0x28)
            self.assertEqual(meta[commu03_d]["parent_size"], 44)
            commu03_hdr = Path(ov_meta["emi/etc/commu03/06"]["header"]).read_text()
            self.assertIn(
                f"#ifndef D_801D1940\n#define D_801D1940 {commu03_d}\n#endif", commu03_hdr
            )

            # 3a. Shared single-owner battle/commu named sub-aliases stay unprefixed;
            #     multi-owner overlay sub-aliases and shop/start D_801D0DE0/D_801D0E20 do not hijack.
            for shared_sym in (
                "g_BattlePartyMode3StepHandlers",
                "g_Fairies",
            ):
                self.assertIn(shared_sym, meta)
            self.assertNotIn("g_BMagicOverlayModeHandlers", meta)
            self.assertIn("ov_bmagic_magic004_03__g_BMagicOverlayModeHandlers", meta)
            self.assertIn("ov_bmagic_magic009_03__g_BMagicOverlayModeHandlers", meta)
            self.assertNotIn("D_801D0DE0", meta)
            self.assertNotIn("D_801D0E20", meta)

            # 3b. emi/etc/shop/00 g_ShopItemId is capped by g_ShopPortraitAtlas TOML size (0x30)
            #     and routed cleanly to bof3_overlay_bss instead of emitted as a sub-alias.
            self.assertNotIn("g_ShopItemId", meta)
            shop_bss = native_gen._resolve_bss_target(0x801E604C)
            self.assertIsNotNone(shop_bss)
            assert shop_bss is not None
            self.assertEqual(shop_bss[0], "bof3_overlay_bss")

            # 4. Every emitted sub-alias strictly satisfies 0 <= offset < parent_size.
            for sym, info in meta.items():
                off = info["offset"]
                size = info["parent_size"]
                self.assertGreaterEqual(off, 0, f"{sym} has negative offset {off}")
                self.assertLess(
                    off,
                    size,
                    f"{sym} offset 0x{off:X} exceeds parent {info['parent']} size 0x{size:X}",
                )

            # 5. Every sub-alias wrapper emits #include before all __asm__ directives
            #    and emits 0 non-global .set / .alt_entry aliases (Mach-O LC_DYSYMTAB safe).
            alias_dir = gen_dir / "sub_aliases"
            wrappers = sorted(alias_dir.glob("*.c"))
            self.assertGreater(len(wrappers), 0)
            for wrap in wrappers:
                txt = wrap.read_text()
                inc_pos = txt.find("#include ")
                asm_pos = txt.find("__asm__(")
                self.assertNotEqual(inc_pos, -1, f"{wrap.name} missing #include")
                self.assertNotEqual(asm_pos, -1, f"{wrap.name} missing __asm__")
                self.assertLess(inc_pos, asm_pos, f"{wrap.name} has __asm__ before #include")
                self.assertNotIn(
                    '__asm__(".set ',
                    txt,
                    f"{wrap.name} should not emit non-global .set aliases",
                )
                self.assertNotIn(
                    '__asm__(".alt_entry ',
                    txt,
                    f"{wrap.name} should not emit non-global .alt_entry aliases",
                )

            # 6. Every manifest ptr_aliases entry across all images is emitted with 64/32-bit strides.
            manifest = json.loads(manifest_path.read_text())
            for m_img in manifest.get("images", []):
                for _addr, sym, _parent, ptr_idx in m_img.get("ptr_aliases", []):
                    self.assertIn(sym, meta, f"missing manifest ptr_alias {sym}")
                    self.assertEqual(meta[sym]["image"], m_img["id"])
                    self.assertEqual(meta[sym]["offset"], ptr_idx * 4)
                    wrap_text = Path(file_overrides[meta[sym]["file"]]).read_text()
                    expected_rhs_64 = (
                        meta[sym]["parent"]
                        if ptr_idx == 0
                        else f"{meta[sym]['parent']} + 0x{ptr_idx * 8:X}"
                    )
                    self.assertIn(f".set {sym}, {expected_rhs_64}", wrap_text)
                    if ptr_idx > 0:
                        expected_rhs_32 = f"{meta[sym]['parent']} + 0x{ptr_idx * 4:X}"
                        self.assertIn(f".set {sym}, {expected_rhs_32}", wrap_text)

            # 7. Generated resident_bss.c uses BOF3_BSS_SLAB_ATTR + = {0} and Mach-O .alt_entry.
            native_gen.generate_native_sources(
                decomp,
                gen_dir,
                ["exe/slus_004_22", "emi/etc/game/00"],
                sdk,
                all_units,
                sym_prefix="_",
            )
            rbss = (gen_dir / "resident_bss.c").read_text()
            self.assertIn(
                '#define BOF3_BSS_SLAB_ATTR __attribute__((section("__DATA,__data"), aligned(16)))',
                rbss,
            )
            for slab in (
                "bof3_psx_arenas",
                "bof3_psx_scratchpad",
                "bof3_slus_bss_1",
                "bof3_slus_bss_2",
                "bof3_game_bss",
                "bof3_overlay_bss",
            ):
                self.assertIn(f"{slab}[", rbss)
                self.assertRegex(rbss, rf"{slab}\[[^\]]+\] BOF3_BSS_SLAB_ATTR = \{{0\}};")
            self.assertIn("GameState g_Game BOF3_BSS_SLAB_ATTR = {0};", rbss)
            self.assertIn(
                '#ifdef __APPLE__\n__asm__(".globl _D_1F800002\\n.alt_entry _D_1F800002\\n', rbss
            )
            self.assertIn(".set _D_801D0DE0, _bof3_overlay_bss + 0x29E0", rbss)
            self.assertIn(".set _D_801D0E20, _bof3_overlay_bss + 0x2A20", rbss)
            self.assertIn(
                '.set _D_80147D08, _D_80147CFC + %c0\\n" :: "i"(sizeof(PanelSortItem))',
                rbss,
            )
            self.assertIn(
                '.set _D_80147D0C, _D_80147CFC + %c0\\n" :: "i"(sizeof(PanelSortItem) + offsetof(PanelSortItem, z))',
                rbss,
            )
            self.assertNotIn("_D_80147D0C, _bof3_slus_bss_1", rbss)

    def test_panel_sort_depth_alias_uses_grown_subfield(self) -> None:
        self.assertEqual(
            native_gen._resolve_bss_target(0x80147D08),
            ("D_80147CFC", "sizeof(PanelSortItem)"),
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x80147D0C),
            ("D_80147CFC", "sizeof(PanelSortItem) + offsetof(PanelSortItem, z)"),
        )

    def test_direct_area_worldmap_and_scenario_binding_synthetic(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            decomp = root / "decomp"
            (decomp / "include/area").mkdir(parents=True)
            (decomp / "include/area/map.h").write_text(
                "enum { AREA_ID_TEST_WM = 2 };\n"
                "typedef struct AreaLoad { void* setup; } AreaLoad;\n"
                "typedef struct WorldMapPoint { unsigned char x; } WorldMapPoint;\n"
            )
            (decomp / "src/engine/slus").mkdir(parents=True)
            (decomp / "src/engine/slus/actor_owner_run_data_2.c").write_text(
                "extern unsigned char D_801F3000, D_801F3100, D_801F3200;\n"
                "void* const g_AreaLoads[AREA_COUNT] = {\n"
                "    (void*)&D_801F3000, (void*)&D_801F3100, (void*)&D_801F3200,\n"
                "};\n"
            )
            (decomp / "src/engine/game/00").mkdir(parents=True)
            (decomp / "src/engine/game/00/data.c").write_text(
                "extern unsigned char D_801F4DA0, D_801FE724, D_801FE734;\n"
                "WorldMapRegion g_WorldMapRegions[WORLD_MAP_REGION_COUNT] = {\n"
                "    {0, 0, 0, 0, 0, &D_801F4DA0, AREA_ID_TEST_WM, {0, 0, 0}},\n"
                "};\n"
                "Callback* D_801CD4C0[20] = {(Callback*)&D_801FE724};\n"
                "Callback* D_801CD510[20] = {(Callback*)&D_801FE734};\n"
            )
            # Area 0: data-only zero-function area overlay with non-static AreaLoad.
            (decomp / "src/overlays/area/area000/13").mkdir(parents=True)
            (decomp / "src/overlays/area/area000/13/payload.c").write_text(
                "AreaLoad g_AreaLoad = {0};\n"
            )
            # Area 1: static AreaLoad overlay.
            (decomp / "src/overlays/area/area001/13").mkdir(parents=True)
            (decomp / "src/overlays/area/area001/13/area001.c").write_text(
                "static AreaLoad g_AreaLoad = {0};\n"
            )
            # Area 2: world-map overlay (0x801F2C00) + auxiliary image (0x800F5000).
            (decomp / "src/overlays/area/area002/13").mkdir(parents=True)
            (decomp / "src/overlays/area/area002/13/area002.c").write_text(
                "AreaLoad D_801F3200 = {0};\nWorldMapPoint g_AreaMapPoints[4] = {{0}};\n"
            )
            (decomp / "src/overlays/area/area002/05").mkdir(parents=True)
            (decomp / "src/overlays/area/area002/05/aux.c").write_text(
                "AreaLoad g_AreaLoad = {0};\n"
            )
            # Scenario 0: Callback D_801FE724[5] not listed in manifest h.data.
            (decomp / "src/overlays/scenario/scena00/00").mkdir(parents=True)
            (decomp / "src/overlays/scenario/scena00/00/scena00.c").write_text(
                "Callback D_801FE724[5] = {0};\n"
            )
            manifest = {
                "schema": "test.port-manifest/v1",
                "sdk_names": [],
                "images": [
                    {
                        "id": "exe/slus_004_22",
                        "disc_id": "SLUS_004.22",
                        "load": 0x80140000,
                        "code": [0x80140000, 0x80141000],
                        "funcs": [],
                        "data": [],
                        "imports": [],
                        "subsegments": [],
                        "ptr_aliases": [],
                        "units": [
                            {
                                "key": "src/engine/slus/actor_owner_run_data_2.c",
                                "file": "src/engine/slus/actor_owner_run_data_2.c",
                            }
                        ],
                    },
                    {
                        "id": "emi/etc/game/00",
                        "disc_id": "BIN/ETC/GAME.EMI#0",
                        "load": 0x80195800,
                        "code": [0x80195800, 0x80196000],
                        "funcs": [],
                        "data": [],
                        "imports": [],
                        "subsegments": [],
                        "ptr_aliases": [],
                        "units": [
                            {
                                "key": "src/engine/game/00/data.c",
                                "file": "src/engine/game/00/data.c",
                            }
                        ],
                    },
                    {
                        "id": "emi/world00/area000/13",
                        "disc_id": "BIN/WORLD00/AREA000.EMI#13",
                        "load": 0x801F2C00,
                        "code": [0, 0],
                        "funcs": [],
                        "data": [],
                        "imports": [],
                        "subsegments": [],
                        "ptr_aliases": [],
                        "units": [
                            {
                                "key": "src/overlays/area/area000/13/payload.c",
                                "file": "src/overlays/area/area000/13/payload.c",
                            }
                        ],
                    },
                    {
                        "id": "emi/world00/area001/13",
                        "disc_id": "BIN/WORLD00/AREA001.EMI#13",
                        "load": 0x801F2C00,
                        "code": [0x801F2C04, 0x801F2D00],
                        "funcs": [],
                        "data": [],
                        "imports": [],
                        "subsegments": [],
                        "ptr_aliases": [],
                        "units": [
                            {
                                "key": "src/overlays/area/area001/13/area001.c",
                                "file": "src/overlays/area/area001/13/area001.c",
                            }
                        ],
                    },
                    {
                        "id": "emi/world00/area002/13",
                        "disc_id": "BIN/WORLD00/AREA002.EMI#13",
                        "load": 0x801F2C00,
                        "code": [0x801F2C04, 0x801F2D00],
                        "funcs": [],
                        "data": [],
                        "imports": [],
                        "subsegments": [],
                        "ptr_aliases": [],
                        "units": [
                            {
                                "key": "src/overlays/area/area002/13/area002.c",
                                "file": "src/overlays/area/area002/13/area002.c",
                            }
                        ],
                    },
                    {
                        "id": "emi/world00/area002/05",
                        "disc_id": "BIN/WORLD00/AREA002.EMI#5",
                        "load": 0x800F5000,
                        "code": [0x800F5004, 0x800F5100],
                        "funcs": [],
                        "data": [],
                        "imports": [],
                        "subsegments": [],
                        "ptr_aliases": [],
                        "units": [
                            {
                                "key": "src/overlays/area/area002/05/aux.c",
                                "file": "src/overlays/area/area002/05/aux.c",
                            }
                        ],
                    },
                    {
                        "id": "emi/scenario/scena00/00",
                        "disc_id": "BIN/SCENARIO/SCENA00.EMI#0",
                        "load": 0x801F7000,
                        "code": [0x801F7004, 0x801F7100],
                        "funcs": [],
                        "data": [],
                        "imports": [],
                        "subsegments": [],
                        "ptr_aliases": [],
                        "units": [
                            {
                                "key": "src/overlays/scenario/scena00/00/scena00.c",
                                "file": "src/overlays/scenario/scena00/00/scena00.c",
                            }
                        ],
                    },
                ],
            }
            (decomp / "exports").mkdir(parents=True)
            (decomp / "exports/port_manifest.json").write_text(json.dumps(manifest))

            gen_dir = root / "gen"
            all_units = gen_units.load_units(decomp)
            gen_units.emit_images(decomp, gen_dir / "images")
            res_set = {"exe/slus_004_22", "emi/etc/game/00"}
            ov_meta = native_gen.write_overlay_prefix_headers(
                all_units, res_set, gen_dir, set(), decomp / "src", write_files=False
            )
            file_overrides: dict[str, str] = {}
            native_gen.write_resident_addr_wrappers(
                all_units, gen_dir, file_overrides, decomp, ov_meta, gen_dir / "images"
            )
            file_overrides.update(
                native_gen.write_static_fn_wrappers(
                    all_units, res_set, gen_dir, ov_meta, set(), decomp / "src", decomp=decomp
                )
            )
            native_gen.write_if_changed(
                gen_dir / "ov_meta.json", json.dumps(ov_meta, sort_keys=True) + "\n"
            )
            native_gen.generate_native_sources(
                decomp, gen_dir, ["exe/slus_004_22", "emi/etc/game/00"], set(), all_units
            )

            res_al = (gen_dir / "resident_wrappers/res_actor_owner_run_data_2.c").read_text()
            self.assertIn("(void*)&ov_world00_area000_13__g_AreaLoad", res_al)
            self.assertIn("(void*)&D_801F3100", res_al)  # static AreaLoad stays window-bound
            self.assertIn("(void*)&ov_world00_area002_13__D_801F3200", res_al)
            self.assertNotIn("area002_05", res_al)

            res_wm = (gen_dir / "resident_wrappers/res_data.c").read_text()
            self.assertIn("(WorldMapPoint*)&g_AreaMapPoints", res_wm)
            self.assertNotIn("&D_801F4DA0", res_wm)

            # Static AreaLoad + both scenario slots are bound; direct-linked slots vanished.
            win_txt = (gen_dir / "overlay_windows.c").read_text()
            self.assertNotIn("D_801F3000", win_txt)
            self.assertNotIn("D_801F3200", win_txt)
            self.assertNotIn("D_801F4DA0", win_txt)
            self.assertIn("D_801F3100", win_txt)
            self.assertIn("D_801FE724", win_txt)
            self.assertIn("D_801FE734", win_txt)

            a1_slots = {b[0] for b in ov_meta["emi/world00/area001/13"]["window_bindings"]}
            self.assertEqual(a1_slots, {"D_801F3100"})
            sc_slots = {b[0] for b in ov_meta["emi/scenario/scena00/00"]["window_bindings"]}
            self.assertEqual(sc_slots, {"D_801FE724", "D_801FE734"})

    def test_real_decomp_typed_areas_worldmaps_and_scenarios_all_bound(self) -> None:
        decomp = Path(__file__).resolve().parents[2] / "third_party" / "bof3-decomp"
        manifest_path = decomp / "exports" / "port_manifest.json"
        if not manifest_path.is_file():
            self.skipTest("bof3-decomp manifest not checked out")

        manifest = json.loads(manifest_path.read_text())
        all_units = [
            u
            for u in gen_units.load_units(decomp)
            if not u["key"].startswith("src/engine/sdk/") and u["image"] != "exe/logo"
        ]
        res_set = {"exe/slus_004_22", "emi/etc/game/00"}
        sdk = set(manifest.get("sdk_names", []))

        with tempfile.TemporaryDirectory() as tmp:
            gen_dir = Path(tmp)
            gen_units.emit_images(decomp, gen_dir / "images")
            ov_meta = native_gen.write_overlay_prefix_headers(
                all_units, res_set, gen_dir, sdk, decomp / "src", write_files=False
            )
            file_overrides: dict[str, str] = {}
            native_gen.write_resident_addr_wrappers(
                all_units, gen_dir, file_overrides, decomp, ov_meta, gen_dir / "images"
            )
            native_gen.write_static_fn_wrappers(
                all_units, res_set, gen_dir, ov_meta, sdk, decomp / "src", decomp=decomp
            )

            # 1. All 10 non-null g_WorldMapRegions map_points slots are direct-linked.
            self.assertEqual(native_gen._scan_world_map_region_slots(decomp, gen_dir), {})

            # 2. All 38 D_801CD4C0 / D_801CD510 scenario handler slots are bound by their scenario.
            sc_expected = native_gen._scan_scenario_table_slots(decomp, gen_dir)
            for sid, slot_list in sc_expected.items():
                img = f"emi/scenario/scena{sid:02d}/00"
                bound_syms = {b[0] for b in ov_meta[img]["window_bindings"]}
                for slot_sym, _ in slot_list:
                    self.assertIn(slot_sym, bound_syms, f"Unbound scenario slot {img} {slot_sym}")

            # 3. Every area overlay with a typed AreaLoad (including all 19 data-only area overlays)
            # is either direct-linked in res_actor_owner_run_data_2.c or bound via window_bindings.
            remaining_area_slots = native_gen._scan_area_load_slots(decomp, gen_dir)
            units_by_img: dict[str, list[Path]] = {}
            for u in all_units:
                units_by_img.setdefault(u["image"], []).append(Path(u["file"]))
            typed_count = 0
            data_only_count = 0
            for m_img in manifest["images"]:
                iid = m_img["id"]
                am = native_gen._AREA_IMG_RE.match(iid)
                if not am or int(m_img["load"]) != native_gen._AREA_LOAD_BASE:
                    continue
                aid = int(am.group(1))
                has_typed = any(
                    native_gen._AREA_LOAD_DEF_RE.search(
                        native_gen.COMMENT_RE.sub(" ", p.read_text(errors="replace"))
                    )
                    for p in units_by_img.get(iid, ())
                )
                if not m_img.get("funcs"):
                    data_only_count += 1
                    self.assertNotIn(
                        aid,
                        remaining_area_slots,
                        f"Data-only area overlay {iid} (area {aid}) must be direct-linked",
                    )
                if has_typed:
                    typed_count += 1
                    if aid in remaining_area_slots:
                        slot_sym = remaining_area_slots[aid][0]
                        bound_syms = {b[0] for b in ov_meta[iid]["window_bindings"]}
                        self.assertIn(
                            slot_sym,
                            bound_syms,
                            f"Typed AreaLoad overlay {iid} (area {aid}) slot {slot_sym} is unbound",
                        )
            self.assertGreaterEqual(typed_count, 152)
            self.assertEqual(data_only_count, 19)
            # Ratchet: remaining unbound area slots are strictly the upstream-untyped decomp areas.
            unbound_areas = [
                aid
                for aid, (sym, _) in remaining_area_slots.items()
                if not any(
                    sym in {b[0] for b in ov_meta[img]["window_bindings"]}
                    for img in ov_meta
                    if img.startswith("emi/world") and f"/area{aid:03d}/" in img
                )
            ]
            self.assertLessEqual(len(unbound_areas), 48)

    def test_grown_global_width_guard_catches_narrow_flat_bss_alias(self) -> None:
        grown_by_name = {name: (addr, decl) for addr, _, name, decl in native_gen.GROWN_GLOBALS}
        self.assertIn("g_GfxUploadCursor", grown_by_name)
        self.assertEqual(grown_by_name["g_GfxUploadCursor"][0], 0x801459FC)

        manifest = {
            "grown_globals": [
                {"addr": 0x801459FC, "name": "g_TestCursor", "size": 4, "type": "u8*"},
                {"addr": 0x80145B00, "name": "g_TestTable", "size": 16, "type": "u32*[4]"},
                {"addr": 0x80145C00, "name": "g_TestStruct", "size": 0x90, "type": "GfxFrame"},
            ]
        }
        all_addrs = {
            "g_TestCursor": 0x801459FC,
            "g_NextAfterCursor": 0x80145A00,
            "g_TestTable": 0x80145B00,
            "g_NextAfterTable": 0x80145B10,
            "g_TestStruct": 0x80145C00,
            "g_NextAfterStruct": 0x80145C90,
        }

        with self.assertRaises(RuntimeError) as ctx:
            native_gen._validate_grown_globals_coverage(
                manifest,
                [("g_TestCursor", "bof3_slus_bss_1", 0x59FC)],
                all_addrs,
            )
        self.assertIn("g_TestCursor", str(ctx.exception))
        self.assertIn("0x801459FC", str(ctx.exception))
        self.assertIn("gap 4B", str(ctx.exception))

        with self.assertRaises(RuntimeError) as ctx:
            native_gen._validate_grown_globals_coverage(
                manifest,
                [("g_TestTable", "bof3_slus_bss_1", 0x5B00)],
                all_addrs,
            )
        self.assertIn("g_TestTable", str(ctx.exception))
        self.assertIn("32B", str(ctx.exception))

        with self.assertRaises(RuntimeError) as ctx:
            native_gen._validate_grown_globals_coverage(
                manifest,
                [("g_TestStruct", "bof3_slus_bss_1", 0x5C00)],
                all_addrs,
            )
        self.assertIn("g_TestStruct", str(ctx.exception))

        # Promoted globals (not aliased into a flat BSS slab) and wider-gap slots pass.
        native_gen._validate_grown_globals_coverage(manifest, [], all_addrs)
        native_gen._validate_grown_globals_coverage(
            manifest,
            [("g_TestCursor", "bof3_slus_bss_1", 0x59FC)],
            {"g_TestCursor": 0x801459FC, "g_NextAfterCursor": 0x80145A04},
        )

    def test_check_symbols_detects_missing_and_leaked_overlay_symbols(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            decomp = root / "decomp"
            (decomp / "exports").mkdir(parents=True)
            manifest = {
                "schema": "test.port-manifest/v1",
                "sdk_names": [],
                "images": [
                    {
                        "id": "emi/battle/battle/03",
                        "disc_id": "BIN/BATTLE/BATTLE.EMI#3",
                        "load": 0x801D0000,
                        "module_id": 0x11223344,
                        "code": [0x801D0000, 0x801D1000],
                        "funcs": [[0x801D0100, 0x20, "Battle_Update"]],
                        "data": [],
                        "imports": [[0x800C18FC, "func_800C18FC", ["emi/boss/boss004/13"]]],
                        "subsegments": [],
                        "ptr_aliases": [],
                        "units": [
                            {
                                "key": "src/overlays/battle/battle/03/battle.c",
                                "file": "src/overlays/battle/battle/03/battle.c",
                            }
                        ],
                    }
                ],
            }
            (decomp / "exports/port_manifest.json").write_text(json.dumps(manifest))
            gen_dir = root / "gen"
            gen_dir.mkdir(parents=True)
            (gen_dir / "ov_meta.json").write_text(
                json.dumps(
                    {
                        "emi/battle/battle/03": {
                            "prefix": "ov_battle_battle_03__",
                            "funcs": ["Battle_Update"],
                            "unprefixed_funcs": [],
                            "vars": ["g_BattleVars"],
                            "unprefixed_vars": [],
                            "static_fn_slots": {},
                        }
                    }
                )
            )
            (gen_dir / "sub_alias_meta.json").write_text("{}")
            (gen_dir / "tramp_syms.json").write_text(json.dumps({"func_800C18FC": 0x800C18FC}))

            ok_syms = {
                "ov_battle_battle_03__Battle_Update",
                "ov_battle_battle_03__g_BattleVars",
                "bof3_slot_800C18FC",
                "func_800C18FC",
            }
            self.assertEqual(check_symbols.verify_linked_symbols(ok_syms, decomp, gen_dir), [])

            leaked = ok_syms | {"Battle_Update"}
            errs = check_symbols.verify_linked_symbols(leaked, decomp, gen_dir)
            self.assertTrue(any("leaked" in e and "Battle_Update" in e for e in errs), errs)

            missing = {"ov_battle_battle_03__Battle_Update", "func_800C18FC"}
            errs_missing = check_symbols.verify_linked_symbols(missing, decomp, gen_dir)
            self.assertTrue(any("bof3_slot_800C18FC" in e for e in errs_missing), errs_missing)
            self.assertTrue(
                any("ov_battle_battle_03__g_BattleVars" in e for e in errs_missing), errs_missing
            )

    def test_ui_panels_callbacks_and_mutable_regions_exclusions(self) -> None:
        decomp = ROOT / "third_party" / "bof3-decomp"
        if not (decomp / "exports" / "port_manifest.json").is_file():
            return
        code_ptrs = native_gen._scan_data_named_code_ptrs(decomp)
        for sym in (
            "func_801D2F9C",
            "func_80199558",
            "func_801E9074",
            "func_801EFD98",
            "func_800B0180",
            "func_801E8D14",
            "func_801E27BC",
            "func_800B2088",
        ):
            self.assertIn(sym, code_ptrs)
        sample = (
            "const int kConst = 1;\n"
            "PORT(const) BattleSelection g_BattleSelections[2] = {0};\n"
            "static PORT(const) u8 s_PortConst[4] = {0};\n"
            "int g_MutableCounter = 0;\n"
            "static int s_MutableFlag = 0;\n"
        )
        ext_vars, static_vars = native_gen._scan_tu_c_vars(sample)
        self.assertIn("g_BattleSelections", ext_vars)
        self.assertIn("s_PortConst", static_vars)
        mut = native_gen._scan_tu_mutable_vars(sample)
        self.assertIn("g_MutableCounter", mut)
        self.assertIn("s_MutableFlag", mut)
        self.assertNotIn("kConst", mut)
        self.assertNotIn("g_BattleSelections", mut)
        self.assertNotIn("s_PortConst", mut)

    def test_no_leaked_grown_subfields_guard_and_manifest_audit(self) -> None:
        # Guard must reject any flat-slab alias falling inside a GROWN_GLOBALS range.
        with self.assertRaises(RuntimeError) as ctx:
            native_gen._check_no_leaked_grown_subfields([("D_80148355", "bof3_slus_bss_1", 0x8355)])
        self.assertIn("D_80148355", str(ctx.exception))
        self.assertIn("g_UIPanelTasks", str(ctx.exception))

        # Guard passes when alias targets the grown struct or sits outside GROWN_GLOBALS.
        native_gen._check_no_leaked_grown_subfields(
            [
                ("D_80148355", "g_UIPanelTasks", "sizeof(MenuPanelTask) + 0x1"),
                ("D_801481B8", "bof3_slus_bss_1", 0x81B8),
            ]
        )

        # Spot-check structured stride & offsetof resolution across grown globals.
        self.assertEqual(
            native_gen._resolve_bss_target(0x80148330),
            ("g_UIPanelTasks", 0),
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x80148355),
            ("g_UIPanelTasks", "sizeof(MenuPanelTask) + 0x1"),
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x80148350),
            ("g_UIPanelTasks", "offsetof(MenuPanelTask, item_table)"),
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x80142F94),
            (
                "g_AreaCellPacketLists",
                "90 * sizeof(AreaCellPacketList) + offsetof(AreaCellPacketList, tail)",
            ),
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x80143BB4),
            ("g_SysThreads", "offsetof(Thread, tail) + 0x2C"),
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x80146386),
            ("g_Battle", "offsetof(BattleState, target_selector) + 0x2"),
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x80146888 + 0x98 + 0x5C, use_g_actors=True),
            ("g_Actors", "sizeof(Actor) + offsetof(Actor, script_pc) + 0x4"),
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x80143FC8 + 0x74 + 0x4C),
            ("g_SpawnedActors", "sizeof(SpawnedActor) + offsetof(SpawnedActor, sprite_section)"),
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x801490C5),
            ("g_UIMessageState", "offsetof(MessageState, phase) + 0xD"),
        )
        self.assertEqual(
            native_gen._resolve_bss_target(0x801EB4E8),
            ("g_BattleCurrentEnemy", 0),
        )
        # D_801481B8 (MATRIX) is after D_80147CFC[101], not inside it.
        self.assertEqual(
            native_gen._resolve_bss_target(0x801481B8),
            ("bof3_slus_bss_1", 0x81B8),
        )

        # Full real-manifest zero-leak audit across every known symbol address.
        decomp = ROOT / "third_party" / "bof3-decomp"
        manifest = gen_units.load_manifest(decomp)
        if manifest is None:
            return
        all_addrs = native_gen._load_all_toml_data_addrs(decomp)
        spelled_d, _ = native_gen._scan_spelled_symbols(decomp)
        manifest_aliases = {
            str(row["symbol"]): int(row["addr"])
            for row in manifest.get("aliases", {}).values()
            if row.get("symbol")
        }
        combined = {**all_addrs, **spelled_d, **manifest_aliases}
        grown_list = native_gen._grown_globals_for_manifest(manifest)
        use_g_actors = any(cname == "g_Actors" for _, _, cname, _ in grown_list)
        alias_entries: list[tuple[str, str, int | str]] = []
        for sym, addr in sorted(combined.items()):
            target = native_gen._resolve_bss_target(addr, use_g_actors=use_g_actors)
            if target is not None:
                alias_entries.append((sym, target[0], target[1]))
        native_gen._check_no_leaked_grown_subfields(alias_entries, grown_globals=grown_list)


if __name__ == "__main__":
    unittest.main()
