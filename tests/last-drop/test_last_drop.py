"""End-to-end tests for last-drop (3D arena, 3 bosses, procedural audio)."""
import json
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games-3d", "last-drop")
BIN = os.path.join(PROJ, "bin", "last-drop")


def run(args, timeout=120):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout)


def jline(r):
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN)


class LastDropTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout)
        out = r.stdout
        self.assertIn("SELFTEST PASSED", out)
        for tag in ["PASS arena deterministic", "PASS 3 bosses", "PASS boss 0 defeated",
                    "PASS bot run deterministic", "PASS bot cleared all 3 bosses", "PASS procedural audio"]:
            self.assertIn(tag, out)

    def test_bot_fight_progress(self):
        a = jline(run(["--frames", "120"]))
        b = jline(run(["--frames", "120"]))
        self.assertEqual(a["hash"], b["hash"])
        self.assertEqual(a["frames"], 120)
        self.assertEqual(a["boss_index"], 0)
        self.assertLess(a["boss_hp"], 220.0)
        self.assertGreater(a["events"], 0)
        self.assertEqual(a["dead"], 0)
        longer = jline(run(["--frames", "900"]))
        self.assertGreaterEqual(longer["bosses_defeated"], 1)

    def test_audio_wav_generated(self):
        with tempfile.TemporaryDirectory() as td:
            wav = os.path.join(td, "run.wav")
            ppm = os.path.join(td, "frame.ppm")
            d = jline(run(["--frames", "150", "--audio", wav, "--ppm", ppm]))
            self.assertGreater(d["events"], 3)
            data = open(wav, "rb").read()
            self.assertEqual(data[:4], b"RIFF")
            self.assertEqual(data[8:12], b"WAVE")
            fmt, ch, sr, _, align, bits = struct.unpack("<HHIIHH", data[20:36])
            self.assertEqual((fmt, ch, sr, align, bits), (1, 1, 22050, 2, 16))
            dsize = struct.unpack("<I", data[40:44])[0]
            self.assertEqual(dsize, 22050 * 10 * 2)
            self.assertEqual(len(data), 44 + dsize)
            pcm = struct.unpack("<%dh" % (22050 * 10), data[44:])
            self.assertGreater(max(pcm), 2000)
            self.assertLess(min(pcm), -2000)
            self.assertGreater(len(set(pcm)), 1000)
            img = open(ppm, "rb").read()
            self.assertTrue(img.startswith(b"P6\n960 600\n255\n"))
            self.assertEqual(len(img), len(b"P6\n960 600\n255\n") + 960 * 600 * 3)

    def test_bench(self):
        d = jline(run(["--bench", "120"]))
        self.assertEqual(d["mode"], "bench")
        self.assertGreater(d["fps"], 30.0)

    def test_window_stage_uses_sdl3(self):
        """The window/input layer is the Modern C+ SDL3 Stage class, not an AppKit shim."""
        src_dir = os.path.join(PROJ, "src")
        self.assertFalse(os.path.exists(os.path.join(src_dir, "mac_window.m")))
        self.assertFalse(os.path.exists(os.path.join(src_dir, "mac_window.h")))
        self.assertTrue(os.path.exists(os.path.join(src_dir, "stage.hp")))
        src = open(os.path.join(src_dir, "main.cp")).read()
        self.assertIn('#include "stage.hp"', src)
        self.assertNotIn("mac_window", src)
        self.assertIn("Stage ui = Stage(", src)

    def test_windowed_mode_dummy_video(self):
        """Exercise the SDL3 Stage present/input loop headlessly with the dummy video driver."""
        with tempfile.TemporaryDirectory() as td:
            shot = os.path.join(td, "win.ppm")
            env = dict(os.environ, SDL_VIDEODRIVER="dummy")
            r = subprocess.run([BIN] + ["--auto", "default", "--seconds", "0.2", "--shot", shot], capture_output=True, text=True, timeout=120, env=env)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            d = json.loads(r.stdout.strip().splitlines()[-1])
            self.assertGreaterEqual(d["frames"], 1)
            with open(shot, "rb") as fh:
                data = fh.read()
            self.assertTrue(data.startswith(b"P6\n960 600\n255\n"))
            self.assertGreater(len(data), 100000)


if __name__ == "__main__":
    unittest.main()
