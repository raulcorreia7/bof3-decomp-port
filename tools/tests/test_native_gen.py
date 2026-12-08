from __future__ import annotations

import json
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "gen"))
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

    def test_repo_sub_aliases_bounds_and_wrapper_ordering(self) -> None:
        decomp = ROOT / "third_party" / "bof3-decomp"
        if not (decomp / "config" / "symbols").is_dir():
            self.skipTest("third_party/bof3-decomp submodule not initialized")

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
            )

            # 1. Zero jtbl_* symbols emitted as sub-aliases.
            jtbl_syms = [s for s in meta if s.startswith("jtbl_")]
            self.assertEqual(jtbl_syms, [])

            # 2. Lifted overlay_data*.c single-definition symbols resolve to exact offset 0.
            self.assertIn("D_801F42C8", meta)
            self.assertEqual(meta["D_801F42C8"]["image"], "emi/world01/area041/13")
            self.assertEqual(meta["D_801F42C8"]["parent"], "area041_13_payload")
            self.assertEqual(meta["D_801F42C8"]["offset"], 0)

            self.assertIn("D_801EF078", meta)
            self.assertEqual(meta["D_801EF078"]["image"], "emi/bmagic/magic216/00")
            self.assertEqual(meta["D_801EF078"]["parent"], "func_801EF078")
            self.assertEqual(meta["D_801EF078"]["offset"], 0)

            # 2b. Address-stamped static s_gap_<HEX> arrays own their own spans instead of
            #     spilling past the preceding typed struct/array (area075_13, area189_13).
            self.assertIn("D_801F5890", meta)
            self.assertEqual(meta["D_801F5890"]["parent"], "s_gap_801F5870")
            self.assertEqual(meta["D_801F5890"]["offset"], 0x20)
            self.assertIn("g_Area075OpponentGauge", meta)
            self.assertEqual(meta["g_Area075OpponentGauge"]["parent"], "s_gap_801F5870")
            self.assertEqual(meta["g_Area075OpponentGauge"]["offset"], 0x5C)
            self.assertIn("D_801F6389", meta)
            self.assertEqual(meta["D_801F6389"]["parent"], "s_gap_801F6388")
            self.assertEqual(meta["D_801F6389"]["offset"], 1)
            self.assertIn("D_801F638A", meta)
            self.assertEqual(meta["D_801F638A"]["parent"], "s_gap_801F6388")
            self.assertEqual(meta["D_801F638A"]["offset"], 2)

            # 3. commu03/06 D_801D1940 resolves inside s_gap_801D1918[44] at exact offset 0x28.
            self.assertIn("D_801D1940", meta)
            self.assertEqual(meta["D_801D1940"]["image"], "emi/etc/commu03/06")
            self.assertEqual(meta["D_801D1940"]["parent"], "s_gap_801D1918")
            self.assertEqual(meta["D_801D1940"]["offset"], 0x28)
            self.assertEqual(meta["D_801D1940"]["parent_size"], 44)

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

            # 6. Generated resident_bss.c uses BOF3_BSS_SLAB_ATTR + = {0} and Mach-O .alt_entry.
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


if __name__ == "__main__":
    unittest.main()
