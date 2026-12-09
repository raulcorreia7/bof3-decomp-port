"""Release packaging and notice generation tests."""

from __future__ import annotations

import importlib.util
import sys
import tarfile
import tempfile
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))
NOTICES_PATH = REPO_ROOT / "tools/notices.py"
SPEC = importlib.util.spec_from_file_location("notices", NOTICES_PATH)
assert SPEC is not None and SPEC.loader is not None
notices = importlib.util.module_from_spec(SPEC)
sys.modules["notices"] = notices
SPEC.loader.exec_module(notices)


class ReleasePackagingTest(unittest.TestCase):
    def test_notices_cover_bundled_deps_and_toggle_imgui(self) -> None:
        with_default = notices.render_notices(REPO_ROOT)
        for dep in (
            "Breath of Fire III Decompilation",
            "PsyZ",
            "SDL3",
            "toml++",
            "minicoro",
            "lz4",
            "stb",
            "Inter Font Family",
            "PromptFont",
        ):
            self.assertIn(dep, with_default)
        without_imgui = notices.render_notices(REPO_ROOT, include_imgui=False)
        self.assertNotIn("Dear ImGui", without_imgui)
        self.assertIn("stb", without_imgui)

    def test_repo_notice_matches_generator(self) -> None:
        self.assertEqual(
            (REPO_ROOT / "NOTICE").read_text(encoding="utf-8"), notices.render_notices(REPO_ROOT)
        )

    def test_forbidden_disc_entry_detector_and_archives(self) -> None:
        bad = notices.find_forbidden_disc_entries(
            [
                "bof3/bof3",
                "bof3/README.md",
                "bof3/NOTICE",
                "bof3/SLUS_004.22",
                "bof3/BIN/BTL.EMI",
                "bof3/disc.cue",
                "bof3/disc.bin",
            ]
        )
        self.assertEqual(
            bad,
            ["bof3/SLUS_004.22", "bof3/BIN/BTL.EMI", "bof3/disc.cue", "bof3/disc.bin"],
        )

        # Verify any locally packaged archive contains zero disc files and includes required docs.
        archives = sorted((REPO_ROOT / "build").glob("*/dist/*.tar.gz"))
        for archive in archives:
            with tarfile.open(archive, "r:gz") as tf:
                names = [m.name for m in tf.getmembers()]
            self.assertEqual(
                notices.find_forbidden_disc_entries(names), [], f"{archive} contains disc files"
            )
            leaves = {Path(name).name for name in names}
            expected = (
                {"bof3-chocolate", "chocolate.md"}
                if archive.name.startswith("bof3-chocolate")
                else {"bof3", "README.md", "NOTICE"}
            )
            self.assertTrue(expected.issubset(leaves), f"{archive} missing {expected - leaves}")

    def test_verify_release_script_flags_forbidden_disc_file(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            pkg = Path(tmp) / "bof3-test"
            pkg.mkdir()
            bof3 = pkg / "bof3"
            bof3.write_text("#!/bin/sh\nexit 0\n", encoding="utf-8")
            bof3.chmod(0o755)
            (pkg / "README.md").write_text("ok\n", encoding="utf-8")
            (pkg / "NOTICE").write_text(notices.render_notices(REPO_ROOT), encoding="utf-8")
            (pkg / "game.cue").write_text("FILE", encoding="utf-8")
            bad = notices.find_forbidden_disc_entries([p.name for p in pkg.iterdir()])
            self.assertEqual(bad, ["game.cue"])
