"""Changed-file clang-tidy selection must fail closed to the full tree."""

import importlib
import json
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
lint = importlib.import_module("lint")


class LintSelectionTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name).resolve()
        self.build = self.root / "build"
        self.build.mkdir()
        for path in ("src/a.cpp", "src/b.cc", "src/new.cpp", "tests/test.cxx"):
            source = self.root / path
            source.parent.mkdir(parents=True, exist_ok=True)
            source.write_text("// source\n")
        commands = [
            {"directory": str(self.root), "file": path, "command": "c++"}
            for path in ("src/a.cpp", "src/b.cc", "src/new.cpp", "tests/test.cxx")
        ]
        (self.build / "compile_commands.json").write_text(json.dumps(commands))
        self.root_patch = patch.object(lint, "ROOT", self.root)
        self.root_patch.start()

    def tearDown(self):
        self.root_patch.stop()
        self.temp.cleanup()

    def test_selects_only_changed_compiled_translation_units(self):
        sources, filtered = lint.select_sources(self.build, ["src/a.cpp", "tests/test.cxx"])
        self.assertTrue(filtered)
        self.assertEqual(
            sources,
            sorted((str(self.root / "src/a.cpp"), str(self.root / "tests/test.cxx"))),
        )

    def test_indirect_or_ambiguous_changes_run_full_lint(self):
        all_sources, _ = lint.select_sources(self.build)
        for changed in (
            ["src/shared.h"],
            ["CMakeLists.txt"],
            ["src/deleted.cpp"],
            ["src/old.cpp", "src/new.cpp"],
            ["tools/lint.py"],
            [],
            [""],
        ):
            with self.subTest(changed=changed):
                sources, filtered = lint.select_sources(self.build, changed)
                self.assertFalse(filtered)
                self.assertEqual(sources, all_sources)

    def test_changed_translation_unit_missing_from_database_runs_full_lint(self):
        (self.root / "src/unlisted.cpp").write_text("// unlisted source\n")
        sources, filtered = lint.select_sources(self.build, ["src/unlisted.cpp"])
        self.assertFalse(filtered)
        self.assertEqual(sources, lint.source_files(self.build))

    def test_selected_source_invokes_clang_tidy(self):
        with patch.object(
            lint.subprocess,
            "run",
            return_value=subprocess.CompletedProcess([], 0, stdout="", stderr=""),
        ) as run:
            self.assertEqual(lint.run_lint(self.build, jobs=1, changed=["src/a.cpp"]), 0)
        command = run.call_args.args[0]
        self.assertIn(str(self.root / "build"), command)
        self.assertEqual(command[-1], str(self.root / "src/a.cpp"))

    def test_cli_imports_adjacent_change_helper(self):
        repo = self.root / "git-repo"
        repo.mkdir()

        def git(*args):
            return subprocess.run(
                ["git", *args], cwd=repo, capture_output=True, text=True, check=True
            ).stdout.strip()

        git("init", "-b", "main")
        git("config", "user.name", "Lint test")
        git("config", "user.email", "lint@example.invalid")
        (repo / "base.txt").write_text("base\n")
        git("add", "base.txt")
        git("commit", "-m", "base")
        git("switch", "-c", "feature")
        (repo / "src").mkdir()
        (repo / "src/change.cpp").write_text("// change\n")
        git("add", "src/change.cpp")
        git("commit", "-m", "change")
        git("switch", "main")
        git("merge", "--no-ff", "feature", "-m", "synthetic PR merge")

        empty_build = self.root / "empty-build"
        empty_build.mkdir()
        (empty_build / "compile_commands.json").write_text("[]")
        script = Path(lint.__file__).resolve()
        result = subprocess.run(
            [sys.executable, str(script), "--build", str(empty_build), "--changed"],
            cwd=repo,
            capture_output=True,
            text=True,
            check=False,
        )
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("no C++ sources", result.stderr)
        self.assertNotIn("cannot classify changed paths", result.stderr)

    def test_changed_mode_rejects_non_merge_head(self):
        repo = self.root / "single-commit-repo"
        repo.mkdir()
        subprocess.run(["git", "init", "-q"], cwd=repo, check=True)
        subprocess.run(
            [
                "git",
                "-c",
                "user.name=Lint test",
                "-c",
                "user.email=lint@example.invalid",
                "commit",
                "--allow-empty",
                "-m",
                "base",
            ],
            cwd=repo,
            check=True,
            capture_output=True,
        )
        current = Path.cwd()
        try:
            os.chdir(repo)
            self.assertIsNone(lint.changed_paths())
        finally:
            os.chdir(current)


if __name__ == "__main__":
    unittest.main()
