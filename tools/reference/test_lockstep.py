"""Unit tests for tools/reference/lockstep.py."""

from __future__ import annotations

import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import lockstep


def _make_row(frame: int, seed: int = 0, display: bool = False) -> lockstep.DigestRow:
    return lockstep.DigestRow(
        vblank=frame,
        ram=f"{0x1000 + frame + seed:016x}",
        scratchpad=f"{0x2000 + frame + seed:016x}",
        vram=f"{0x3000 + frame + seed:016x}",
        spu_ram=f"{0x4000 + frame + seed:016x}",
        audio_pcm=f"{0x5000 + frame + seed:016x}",
        display=display,
    )


class LockstepTest(unittest.TestCase):
    def test_parse_digest_log_with_header(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "digests.tsv"
            path.write_text(
                "frame\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\n"
                "1\t0000000000000001\t0000000000000002\t0000000000000003\t0000000000000004\t0000000000000005\n"
                "2\t0000000000000011\t0000000000000012\t0000000000000013\t0000000000000014\t0000000000000015\n",
                encoding="utf-8",
            )
            rows = lockstep.parse_digest_log(path)
            self.assertEqual(len(rows), 2)
            self.assertEqual(rows[0].vblank, 1)
            self.assertEqual(rows[0].vram, "0000000000000003")
            self.assertEqual(rows[1].vblank, 2)
            self.assertEqual(rows[1].audio_pcm, "0000000000000015")

    def test_identical_series_passes(self) -> None:
        rows = [_make_row(i) for i in range(1, 25)]
        res = lockstep.compare_digests("boot", rows, rows)
        self.assertTrue(res.passed)
        self.assertEqual(res.compared_vblanks, 24)
        self.assertIsNone(res.first_divergence)
        self.assertTrue(all(v is None for v in res.per_domain_first.values()))

    def test_bisect_finds_earliest_divergence_even_if_later_reconverges(self) -> None:
        expected = [_make_row(i) for i in range(1, 50)]
        actual = list(expected)
        actual[17] = lockstep.DigestRow(
            vblank=expected[17].vblank,
            ram=expected[17].ram,
            scratchpad=expected[17].scratchpad,
            vram="deadbeefdeadbeef",
            spu_ram=expected[17].spu_ram,
            audio_pcm="cafebabecafebabe",
        )
        res = lockstep.compare_digests("title", expected, actual)
        self.assertFalse(res.passed)
        self.assertIsNotNone(res.first_divergence)
        assert res.first_divergence is not None
        self.assertEqual(res.first_divergence.index, 17)
        self.assertEqual(res.first_divergence.actual_vblank, 18)
        self.assertEqual(res.first_divergence.domains, ("vram", "audio_pcm"))
        self.assertIsNone(res.per_domain_first["ram"])
        self.assertEqual(res.per_domain_first["vram"], 18)
        self.assertEqual(res.per_domain_first["audio_pcm"], 18)

    def test_vblank_offset_alignment(self) -> None:
        expected = [_make_row(i) for i in range(1, 20)]
        actual = [_make_row(0, seed=99), _make_row(0, seed=100), *expected]
        res = lockstep.compare_digests("offset", expected, actual, vblank_offset=2)
        self.assertTrue(res.passed)
        self.assertEqual(res.compared_vblanks, len(expected))

    def test_display_event_ignores_one_vblank_blips(self) -> None:
        pattern = [0, 0, 0, 1, 1, 0, 1, 1, 0, 0, 1, 1]
        rows = [_make_row(i + 1, display=bool(on)) for i, on in enumerate(pattern)]
        self.assertEqual(lockstep.display_edges(rows), [4, 11])
        self.assertEqual(lockstep.event_vblank(rows, "display:2"), 11)
        self.assertIsNone(lockstep.event_vblank(rows, "display:3"))

    def test_parse_digest_log_reads_display_column(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "digests.tsv"
            path.write_text(
                "vblank\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\tdisplay\n"
                "7\t01\t02\t03\t04\t05\t1\n",
                encoding="utf-8",
            )
            rows = lockstep.parse_digest_log(path)
            self.assertEqual((rows[0].vblank, rows[0].display), (7, True))

    def test_cli_compare_mode_and_summary(self) -> None:
        with tempfile.TemporaryDirectory() as tmp:
            a = Path(tmp) / "a.tsv"
            b = Path(tmp) / "b.tsv"
            content = (
                "frame\tram\tscratchpad\tvram\tspu_ram\taudio_pcm\n"
                "1\t000000000000000a\t000000000000000b\t000000000000000c\t000000000000000d\t000000000000000e\n"
            )
            a.write_text(content, encoding="utf-8")
            b.write_text(content, encoding="utf-8")
            exit_code = lockstep.main(
                ["--mode", "compare", "--baseline", str(a), "--candidate", str(b)]
            )
            self.assertEqual(exit_code, 0)

    def test_save_state_mode_skips_without_disc(self) -> None:
        exit_code = lockstep.main(
            [
                "--mode",
                "save-state",
                "--skip-without-disc",
                "--disc",
                "/nonexistent/bof3.cue",
                "--frames",
                "2400",
                "--snapshot-at",
                "450",
            ]
        )
        self.assertEqual(exit_code, lockstep.SKIP_EXIT_CODE)


if __name__ == "__main__":
    unittest.main()
