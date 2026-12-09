"""Tests for route loading, static shot positions and recording explain."""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))

import route  # noqa: E402


class RouteTest(unittest.TestCase):
    def test_shipped_routes_load_with_shots_at_known_positions(self) -> None:
        loaded = route.load(route.ROUTES_DIR / "new-game.txt")
        shots = {c.args[0]: c.at for c in loaded.checks if c.kind == "shot"}
        self.assertEqual(shots["title"], "image:emi/etc/game/01+250")
        self.assertEqual(shots["name_entry"], "image:emi/etc/start/09+358")
        self.assertEqual(loaded.flat.count("\n"), len(loaded.lines))
        dauna = route.load(route.ROUTES_DIR / "dauna-exit.txt")
        self.assertEqual(dauna.requires, ["fast-cd-load"])

    def test_tap_length_matches_the_game(self) -> None:
        source = (REPO_ROOT / "src/engine/keybindings.h").read_text(encoding="utf-8")
        self.assertIn(f"kTapVBlanks = {route.TAP_VBLANKS};", source)

    def test_bad_runner_statements_name_the_line(self) -> None:
        cases = [
            "shot Title",
            "expect image",
            "compare display min 1",
            "require warp",
            "include nope",
        ]
        for text in cases:
            with tempfile.TemporaryDirectory() as tmp:
                path = Path(tmp) / "bad.txt"
                path.write_text(f"wait vblanks 1\n{text}\n", encoding="utf-8")
                with self.assertRaisesRegex(route.RouteError, r"bad\.txt:2"):
                    route.load(path)

    def test_explain_anchors_presses_to_installs_and_folds_taps(self) -> None:
        recording = "".join(f"at {100 + 80 * i} hold cross for 8\n" for i in range(4))
        recording += "at 700 hold start for 12\n"
        out = route.explain(recording, [(90, "emi/a"), (500, "emi/b"), (600, "emi/a")])
        self.assertEqual(
            out.splitlines(),
            [
                "wait image emi/a",
                "wait vblanks 10",
                "press cross every 80 for 248",
                "wait image emi/b",
                "wait vblanks 200",
                "hold start for 12",
            ],
        )
        self.assertEqual(
            route.explain("at 5 hold up right for 3\n", []), "at 5 hold up right for 3\n"
        )


if __name__ == "__main__":
    unittest.main()
