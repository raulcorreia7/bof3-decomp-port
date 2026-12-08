from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "gen"))
import image  # noqa: E402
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
            img_dir = root / "gen" / "images"
            img_dir.mkdir(parents=True)
            (img_dir / "exe+slus_004_22.image.h").write_text(
                'IMAGE("exe/slus_004_22", "SLUS_004.22", 0x80140000, 0x80141000)\n'
                'FUNC(0x80140010, 0x10, "ResidentFn")\n'
            )
            (img_dir / "emi+world00+area000+13.image.h").write_text(
                'IMAGE("emi/world00/area000/13", "BIN/WORLD00/AREA000.EMI#13", 0x801F2C00, 0x801F2C40)\n'
                'FUNC(0x801F2C04, 0x10, "func_801F2C04")\n'
                'FUNC(0x801F2C20, 0x10, "HelperFn")\n'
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
        self.assertEqual(
            native_gen._resolve_bss_target(0x1F800044),
            ("bof3_psx_scratchpad", "offsetof(ScratchPad, self)"),
        )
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
        self.assertIn("const void* target = bof3_slot_801D1740;", void_lines)
        self.assertIn('bof3_unbound_call(0x801D1740u, "Menu_DispatchStep")', void_lines)
        self.assertNotIn("bof3_resolve_fn", void_lines)

        typed_lines = "\n".join(
            native_gen._emit_trampoline(
                "func_801F2C64", 0x801F2C64, "s32", "s32 entry_x, s32 entry_y"
            )
        )
        self.assertIn("s32 func_801F2C64(s32 a0, s32 a1)", typed_lines)
        self.assertIn("typedef s32 (*Fn)(s32, s32);", typed_lines)
        self.assertIn("const void* target = bof3_slot_801F2C64;", typed_lines)
        self.assertIn("return ((Fn)target)(a0, a1);", typed_lines)

    def test_static_data_slot_wrapper_and_binding(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            decomp = root / "decomp"
            (decomp / "src/engine/slus").mkdir(parents=True)
            (decomp / "src/engine/game/00").mkdir(parents=True)
            (decomp / "src/engine/slus/actor_owner_run_data_2.c").write_text(
                "void* g_AreaLoads[5] = { 0, 0, 0, 0, (void*)&D_801F3988 };\n"
            )
            scena_c0 = ["0"] * 20
            scena_c0[16] = "(Callback*)&D_801F8570"
            scena_10 = ["0"] * 20
            scena_10[16] = "(Callback*)&D_801F8574"
            (decomp / "src/engine/game/00/data.c").write_text(
                "void* g_ScenarioHandlers[] = { &D_801F8538 };\n"
                f"Callback* D_801CD4C0[20] = {{ {', '.join(scena_c0)} }};\n"
                f"Callback* D_801CD510[20] = {{ {', '.join(scena_10)} }};\n"
            )
            ov_src = decomp / "src/overlays/scenario/scena16/00/scene_setup.c"
            ov_src.parent.mkdir(parents=True)
            ov_src.write_text(
                "static void Scene_RunFrame(void) {}\n"
                "static ScenarioCallbacks s_SceneCallbacks = { (void*)Scene_RunFrame };\n"
            )
            area_src = decomp / "src/overlays/area/area004/09/area004_09.c"
            area_src.parent.mkdir(parents=True)
            area_src.write_text("AreaLoad g_AreaLoad = { 0 };\n")

            gen = root / "gen"
            img_dir = gen / "images"
            img_dir.mkdir(parents=True)
            (img_dir / "emi+scenario+scena16+00.image.h").write_text(
                'IMAGE("emi/scenario/scena16/00", "BIN/SCENARIO/SCENA16.EMI#0", 0x801F6C00, 0x801F8578)\n'
                "FUNC(0x801F6C90, 0x3C, Scene_RunFrame)\n"
                "DATA(0x801F8538, s_SceneCallbacks)\n"
            )
            (img_dir / "emi+world00+area004+09.image.h").write_text(
                'IMAGE("emi/world00/area004/09", "BIN/WORLD00/AREA004.EMI#9", 0x801F2C00, 0x801F39CC)\n'
            )
            units = [
                {"image": "emi/scenario/scena16/00", "file": str(ov_src)},
                {"image": "emi/world00/area004/09", "file": str(area_src)},
            ]
            ov_meta = native_gen.write_overlay_prefix_headers(
                units, set(), gen, set(), decomp / "src"
            )
            overrides = native_gen.write_static_fn_wrappers(
                units, set(), gen, ov_meta, set(), decomp / "src", decomp=decomp
            )
            self.assertIn(str(ov_src), overrides)
            self.assertIn(str(area_src), overrides)
            wrap_text = Path(overrides[str(ov_src)]).read_text()
            self.assertIn("#include <stddef.h>", wrap_text)
            self.assertIn("ov_scenario_scena16_00__dptr_D_801F8538", wrap_text)
            self.assertIn("ov_scenario_scena16_00__dptr_D_801F8570", wrap_text)
            self.assertIn("ov_scenario_scena16_00__dptr_D_801F8574", wrap_text)
            self.assertIn("(14u * sizeof(void*))", wrap_text)
            self.assertIn("(15u * sizeof(void*))", wrap_text)

            area_wrap = Path(overrides[str(area_src)]).read_text()
            self.assertIn("ov_world00_area004_09__dptr_D_801F3988", area_wrap)
            self.assertIn("&g_AreaLoad", area_wrap)

            native_gen._emit_program_images_cpp(
                gen / "program_images.cpp",
                img_dir,
                [],
                set(),
                ov_meta,
                {
                    "D_801F8538": 0x801F8538,
                    "D_801F8570": 0x801F8570,
                    "D_801F8574": 0x801F8574,
                    "D_801F3988": 0x801F3988,
                },
                set(),
            )
            cpp_text = (gen / "program_images.cpp").read_text()
            self.assertIn(
                "{D_801F8538, nullptr, 0u, &ov_scenario_scena16_00__dptr_D_801F8538, "
                "&ov_scenario_scena16_00__dsz_D_801F8538}",
                cpp_text,
            )
            self.assertIn(
                "{D_801F8570, nullptr, 0u, &ov_scenario_scena16_00__dptr_D_801F8570, "
                "&ov_scenario_scena16_00__dsz_D_801F8570}",
                cpp_text,
            )
            self.assertIn(
                "{D_801F3988, nullptr, 0u, &ov_world00_area004_09__dptr_D_801F3988, "
                "&ov_world00_area004_09__dsz_D_801F3988}",
                cpp_text,
            )

    def test_port_replaced_lz77_resident_funcs(self) -> None:
        self.assertIn("src/engine/cd/lz77/lz77_decode_begin.c", image.PORT_REPLACED_UNITS)
        self.assertIn("src/engine/cd/lz77/lz77_decode_step.c", image.PORT_REPLACED_UNITS)
        self.assertIn("LZ77_DecodeBegin", native_gen.PORT_RESIDENT_FUNCS)
        self.assertIn("LZ77_DecodeStep", native_gen.PORT_RESIDENT_FUNCS)


if __name__ == "__main__":
    unittest.main()
