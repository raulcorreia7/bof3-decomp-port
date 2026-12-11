"""Chocolate symbol-check parsing tests (Mach-O underscore normalization)."""

from __future__ import annotations

import importlib.util
import sys
import unittest
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent
sys.path.insert(0, str(REPO_ROOT / "tools"))
SCRIPT_PATH = REPO_ROOT / "tools/check_chocolate_symbols.py"
SPEC = importlib.util.spec_from_file_location("check_chocolate_symbols", SCRIPT_PATH)
assert SPEC is not None and SPEC.loader is not None
check_chocolate_symbols = importlib.util.module_from_spec(SPEC)
sys.modules["check_chocolate_symbols"] = check_chocolate_symbols
SPEC.loader.exec_module(check_chocolate_symbols)


class ParseDefinedSymbolsTest(unittest.TestCase):
    def test_macho_prefixed_symbols_match_required_game_group(self) -> None:
        stdout = (
            "_SYS_Main T 0000000000000000\n"
            "_machine::Machine::Create T 0000000000000010\n"
            "___Z13some_mangled_v T 0000000000000020\n"
        )
        defined = check_chocolate_symbols._parse_defined_symbols(stdout)
        self.assertIn("SYS_Main", defined)
        game = dict(check_chocolate_symbols.REQUIRED_PATTERNS)["game"]
        self.assertTrue(any(game.search(line) for line in defined))

    def test_elf_symbols_unchanged(self) -> None:
        stdout = "SYS_Main T 0000000000000000\n"
        defined = check_chocolate_symbols._parse_defined_symbols(stdout)
        self.assertEqual(defined, ["SYS_Main"])

    def test_undefined_symbols_excluded(self) -> None:
        stdout = "_SYS_Main U\nSYS_Main U\n"
        defined = check_chocolate_symbols._parse_defined_symbols(stdout)
        self.assertEqual(defined, [])
