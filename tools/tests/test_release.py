"""Release packaging and notice generation tests."""

from __future__ import annotations

import importlib.util
import sys
import tarfile
import unittest
from pathlib import Path

try:
    import yaml
except ImportError:
    yaml = None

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
                {"bof3-classic", "chocolate.md"}
                if archive.name.startswith("bof3-classic")
                else {"bof3-enhanced", "README.md", "NOTICE"}
            )
            self.assertTrue(expected.issubset(leaves), f"{archive} missing {expected - leaves}")

    def test_workflows_valid_and_release_is_draft_only(self) -> None:
        wf_dir = REPO_ROOT / ".github/workflows"
        for name in ("check.yml", "pr.yml", "release.yml"):
            text = (wf_dir / name).read_text(encoding="utf-8")
            self.assertTrue(text.strip(), name)
            if yaml is not None:
                doc = yaml.safe_load(text)
                self.assertIsInstance(doc, dict, name)
        rel_text = (wf_dir / "release.yml").read_text(encoding="utf-8")
        self.assertIn("--draft", rel_text)
        self.assertNotIn("pull_request:", rel_text)
        if yaml is not None:
            rel = yaml.safe_load(rel_text)
            triggers = rel[True] if True in rel else rel["on"]
            self.assertNotIn("pull_request", triggers)
            self.assertIn("workflow_dispatch", triggers)
            self.assertFalse(triggers["workflow_dispatch"]["inputs"]["publish_draft"]["default"])
            self.assertEqual(
                triggers["workflow_dispatch"]["inputs"]["flavor"]["options"],
                ["all", "enhanced", "classic"],
            )
            chk = yaml.safe_load((wf_dir / "check.yml").read_text(encoding="utf-8"))
            self.assertIn("concurrency", chk)
            self.assertIn("linux-static", chk["jobs"])
