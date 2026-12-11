import hashlib
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import speedrun


class SpeedrunGateTest(unittest.TestCase):
    def test_exact_bytes_required(self):
        with tempfile.TemporaryDirectory() as folder:
            root = Path(folder)
            expected = {"game.bin": (3, hashlib.sha1(b"abc").hexdigest())}
            path = root / "game.bin"
            with self.assertRaises(ValueError):
                speedrun.verify_artifacts(root, expected)
            path.write_bytes(b"abc")
            self.assertEqual(
                speedrun.verify_artifacts(root, expected), {"game.bin": expected["game.bin"][1]}
            )
            path.write_bytes(b"abd")
            with self.assertRaises(ValueError):
                speedrun.verify_artifacts(root, expected)
            path.write_bytes(b"abcd")
            with self.assertRaises(ValueError):
                speedrun.verify_artifacts(root, expected)

    @patch.object(speedrun, "git_output")
    def test_checkout_fails_closed(self, git):
        git.side_effect = ["wrong"]
        with self.assertRaises(ValueError):
            speedrun.verify_checkout(Path("."))
        git.side_effect = [speedrun.DECOMP_COMMIT, " M src/game.c"]
        with self.assertRaises(ValueError):
            speedrun.verify_checkout(Path("."))
        git.side_effect = [speedrun.DECOMP_COMMIT, ""]
        speedrun.verify_checkout(Path("."))


if __name__ == "__main__":
    unittest.main()
