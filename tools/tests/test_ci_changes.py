"""PR path classification and full-build event coverage."""

import importlib
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

try:
    import yaml
except ImportError:
    yaml = None

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
ci_changes = importlib.import_module("ci_changes")
BASE = "a" * 40
HEAD = "b" * 40


class ChangedPathsTest(unittest.TestCase):
    def classify(self, changes: bytes, parents: tuple[str, str] = (BASE, HEAD)) -> bool:
        with patch(
            "subprocess.check_output",
            side_effect=["c" * 40, parents[0], parents[1], changes],
        ):
            return ci_changes.docs_only(BASE, HEAD, pull_request=True)

    def test_only_existing_prose_edits_are_docs_only(self) -> None:
        cases = [
            (b"M\0CONTRIBUTING.md\0M\0docs/porting.md\0", True),
            (b"M\0docs/a\nb.png\0", False),
            (b"M\0docs/a.md\0", False),
            (b"D\0docs/porting.md\0", False),
            (b"A\0docs/porting.md\0", False),
            (b"T\0docs/porting.md\0", False),
            (b"M\0README.md\0", False),
            (b"M\0docs/chocolate.md\0", False),
            (b"M\0.github/release-notes.md\0", False),
            (b"M\0tools/guide.md\0", False),
            (b"", False),
        ]
        for changes, expected in cases:
            with self.subTest(changes=changes):
                self.assertEqual(self.classify(changes), expected)

    def test_ambiguous_merge_parents_require_full_ci(self) -> None:
        self.assertFalse(self.classify(b"M\0docs/porting.md\0", (BASE, "c" * 40)))
        with patch("subprocess.check_output", side_effect=subprocess.CalledProcessError(1, "git")):
            self.assertFalse(ci_changes.docs_only(BASE, HEAD, pull_request=True))

    def test_push_requires_checked_out_head_and_ancestor(self) -> None:
        with (
            patch("subprocess.check_output", side_effect=[HEAD, b"M\0docs/porting.md\0"]),
            patch("subprocess.run", return_value=subprocess.CompletedProcess([], 0)),
        ):
            self.assertTrue(ci_changes.docs_only(BASE, HEAD))
        with (
            patch("subprocess.check_output", return_value="c" * 40),
            patch("subprocess.run", return_value=subprocess.CompletedProcess([], 1)),
        ):
            self.assertFalse(ci_changes.docs_only(BASE, HEAD))

    def test_non_pull_request_changed_paths_api_is_unchanged(self) -> None:
        with patch("subprocess.check_output", return_value=b"docs/a.md\0src/file.cpp\0") as diff:
            self.assertEqual(ci_changes.changed_paths(), ["docs/a.md", "src/file.cpp"])
        self.assertIn("--no-renames", diff.call_args.args[0])
        self.assertIn("-z", diff.call_args.args[0])


@unittest.skipUnless(yaml and sys.platform == "linux", "Ubuntu workflow requires PyYAML")
class WorkflowTest(unittest.TestCase):
    def test_full_build_events_without_checkout(self) -> None:
        workflow = yaml.load(
            (ROOT / ".github/workflows/check.yml").read_text(), Loader=yaml.BaseLoader
        )
        triggers = workflow["on"]
        self.assertIn("main", triggers["push"]["branches"])
        self.assertNotIn("paths-ignore", triggers["push"])
        self.assertCountEqual(
            triggers["pull_request"]["types"],
            ["opened", "synchronize", "reopened", "labeled", "unlabeled"],
        )
        steps = workflow["jobs"]["changes"]["steps"]
        checkout = next(step for step in steps if "actions/checkout@" in step.get("uses", ""))
        self.assertEqual(
            checkout["if"], "github.event_name == 'pull_request' || github.event_name == 'push'"
        )
        self.assertEqual(checkout["with"]["fetch-depth"], "2")
        script = next(step["run"] for step in steps if step.get("id") == "filter")
        for event in ("schedule", "workflow_dispatch"):
            with self.subTest(event=event), tempfile.TemporaryDirectory() as work:
                self.assertIn(event, triggers)
                output = Path(work) / "output"
                env = dict(
                    os.environ, EVENT_NAME=event, GITHUB_OUTPUT=str(output), LABELS_JSON="null"
                )
                subprocess.run(["bash", "-ec", script], cwd=work, env=env, check=True)
                self.assertCountEqual(
                    output.read_text().splitlines(), ["docs_only=false", "full_ci=true"]
                )

    def test_full_ci_label_overrides_docs_fast_path(self) -> None:
        workflow = yaml.load(
            (ROOT / ".github/workflows/check.yml").read_text(), Loader=yaml.BaseLoader
        )
        script = next(
            step["run"]
            for step in workflow["jobs"]["changes"]["steps"]
            if step.get("id") == "filter"
        )
        with tempfile.TemporaryDirectory() as work:
            module = Path(work) / "tools/ci_changes.py"
            module.parent.mkdir()
            module.write_text(
                "import os\ndef docs_only(base, head, **kwargs): return os.environ['TEST_DOCS_ONLY'] == 'true'\n"
            )
            for labels, docs_only, expected in (
                ('["full-ci"]', "true", ["docs_only=false", "full_ci=true"]),
                ("[]", "true", ["docs_only=true", "full_ci=false"]),
            ):
                output = Path(work) / "output"
                env = dict(
                    os.environ,
                    EVENT_NAME="pull_request",
                    GITHUB_OUTPUT=str(output),
                    LABELS_JSON=labels,
                    BASE_SHA=BASE,
                    HEAD_SHA=HEAD,
                    TEST_DOCS_ONLY=docs_only,
                )
                subprocess.run(["bash", "-ec", script], cwd=work, env=env, check=True)
                self.assertCountEqual(output.read_text().splitlines(), expected)
                output.unlink()

    def test_main_prose_push_skips_expensive_platform_ci(self) -> None:
        workflow = yaml.load(
            (ROOT / ".github/workflows/check.yml").read_text(), Loader=yaml.BaseLoader
        )
        script = next(
            step["run"]
            for step in workflow["jobs"]["changes"]["steps"]
            if step.get("id") == "filter"
        )
        with tempfile.TemporaryDirectory() as work:
            module = Path(work) / "tools/ci_changes.py"
            module.parent.mkdir()
            module.write_text(
                "import os\ndef docs_only(base, head, **kwargs): return os.environ['TEST_DOCS_ONLY'] == 'true'\n"
            )
            output = Path(work) / "output"
            env = dict(
                os.environ,
                EVENT_NAME="push",
                GITHUB_OUTPUT=str(output),
                BEFORE_SHA=BASE,
                PUSH_SHA=HEAD,
                TEST_DOCS_ONLY="true",
            )
            subprocess.run(["bash", "-ec", script], cwd=work, env=env, check=True)
            self.assertCountEqual(
                output.read_text().splitlines(), ["docs_only=true", "full_ci=false"]
            )
