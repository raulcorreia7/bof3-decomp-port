"""Unit tests for the declarative TOML simulation suite and runner."""

from __future__ import annotations

import importlib.util
import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))
SIM_PATH = REPO_ROOT / "tools/simulate.py"
SPEC = importlib.util.spec_from_file_location("simulate", SIM_PATH)
assert SPEC is not None and SPEC.loader is not None
simulate = importlib.util.module_from_spec(SPEC)
sys.modules["simulate"] = simulate
SPEC.loader.exec_module(simulate)


class SimulateSuiteTest(unittest.TestCase):
    def test_expand_default_suite_covers_extreme_permutations(self) -> None:
        cases = simulate.expand_suite_toml(REPO_ROOT / "tests/sim/suite.toml")
        ids = {c.case_id for c in cases}
        self.assertIn("frontier-new-game", ids)
        self.assertIn("frontier-idle-title", ids)
        self.assertIn("frontier-dauna-exit", ids)
        self.assertIn("slice-no-disc", ids)
        self.assertIn("slice-title-budget", ids)
        self.assertIn("slice-boot-cue", ids)
        self.assertIn("slice-quiet-log", ids)
        self.assertTrue(all(c.description for c in cases))
        self.assertTrue(all(c.tier in ("quick", "long") for c in cases))

        title_budget = next(c for c in cases if c.case_id == "slice-title-budget")
        self.assertEqual(title_budget.route, "title-budget")
        self.assertEqual(title_budget.tier, "quick")

        headless_budget = next(c for c in cases if c.case_id == "slice-headless-budget")
        self.assertEqual(headless_budget.frames, 6000)
        self.assertEqual(headless_budget.expect.get("max_wall_sec"), 5.0)

        area_lead = [c for c in cases if c.case_id.startswith("extreme-area-lead__")]
        self.assertEqual(len(area_lead), 200 * 8)
        battles = [c for c in cases if c.case_id.startswith("extreme-battle-levels__")]
        self.assertEqual(len(battles), 56 * 2)
        magic = [c for c in cases if c.case_id.startswith("extreme-magic-summons__")]
        self.assertEqual(len(magic), 124)
        scenarios = [c for c in cases if c.case_id.startswith("extreme-scenarios__")]
        self.assertEqual(len(scenarios), 20)

    def test_command_uses_mute_audio_headless_and_live_audio_on_watch(self) -> None:
        cases = simulate.expand_suite_toml(REPO_ROOT / "tests/sim/suite.toml")
        case = next(c for c in cases if c.case_id == "frontier-new-game")
        with tempfile.TemporaryDirectory() as tmp:
            tmp_dir = Path(tmp)
            cmd_headless, audio_path = simulate.build_case_command(
                case,
                Path("/bin/bof3"),
                Path("/disc.cue"),
                tmp_dir,
                watch=False,
                snapshot_override=None,
            )
            self.assertIn("--vanilla", cmd_headless)
            self.assertIn("--headless", cmd_headless)
            self.assertIn("--mute-audio", cmd_headless)
            self.assertIsNotNone(audio_path)

            cmd_watch, watch_audio = simulate.build_case_command(
                case,
                Path("/bin/bof3"),
                Path("/disc.cue"),
                tmp_dir,
                watch=True,
                snapshot_override=None,
            )
            self.assertNotIn("--headless", cmd_watch)
            self.assertNotIn("--mute-audio", cmd_watch)
            self.assertIsNone(watch_audio)

    def test_dauna_route_states_its_non_vanilla_switch(self) -> None:
        cases = simulate.expand_suite_toml(REPO_ROOT / "tests/sim/suite.toml")
        case = next(c for c in cases if c.case_id == "frontier-dauna-exit")
        with tempfile.TemporaryDirectory() as tmp:
            cmd, _ = simulate.build_case_command(
                case,
                Path("/bin/bof3"),
                Path("/disc.cue"),
                Path(tmp),
                watch=False,
                snapshot_override=None,
            )
        self.assertEqual(cmd[cmd.index("--vanilla") + 1], "--fast-cd-load")
        self.assertIn("image:emi/boss/boss004/13+1700", cmd[cmd.index("--shot") + 1])

    def test_random_input_case_has_no_route(self) -> None:
        cases = simulate.expand_suite_toml(REPO_ROOT / "tests/sim/suite.toml")
        case = next(c for c in cases if c.case_id.startswith("soak-boot__seed-1"))
        with tempfile.TemporaryDirectory() as tmp:
            cmd, _ = simulate.build_case_command(
                case,
                Path("/bin/bof3"),
                Path("/d.cue"),
                Path(tmp),
                watch=False,
                snapshot_override=None,
            )
        self.assertEqual(cmd[cmd.index("--seed") + 1], "1")
        self.assertNotIn("--input", cmd)

    def test_isolated_env_never_targets_home_xdg(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            case_dir = Path(tmp) / "case1"
            env = simulate.build_isolated_env(case_dir, watch=False)
            self.assertEqual(env["XDG_DATA_HOME"], str(case_dir / "xdg"))
            self.assertEqual(env["XDG_CONFIG_HOME"], str(case_dir / "xdg"))
            self.assertEqual(env["SDL_VIDEO_DRIVER"], "offscreen")
            self.assertNotIn("SDL_AUDIO_DRIVER", env)


if __name__ == "__main__":
    unittest.main()
