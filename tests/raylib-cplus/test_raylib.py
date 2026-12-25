"""End-to-end tests for raylib-cplus: 8080 emulator, step sequencer, mandelbrot.

Runs the real release binary in headless mode and inspects the produced PPM and
WAV artefacts plus the JSON summaries. GUI mode is verified manually with a
screencapture (see docs/screenshots/raylib-cplus/raylib-cplus-demos.png).
"""
import json
import os
import struct
import subprocess
import tempfile
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games-3d", "raylib-cplus")
BIN = os.path.join(PROJ, "bin", "raylib-cplus")


def run(args, timeout=120):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout)


def last_json(r):
    assert r.returncode == 0, r.stdout + r.stderr
    return json.loads(r.stdout.strip().splitlines()[-1])


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN), "raylib-cplus binary missing after build"


def read_ppm(path):
    with open(path, "rb") as f:
        data = f.read()
    header_end = data.index(b"255\n") + 4
    magic, dims, maxv = data[:header_end].split(b"\n")[:3]
    w, h = map(int, dims.split())
    assert magic == b"P6" and maxv == b"255"
    body = data[header_end:]
    assert len(body) == w * h * 3
    return w, h, body


class RaylibCplusTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_selftest(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout)
        self.assertIn("SELFTEST PASSED", r.stdout)
        self.assertIn("PASS 8080 sum 1..10 = 55", r.stdout)
        self.assertIn("PASS 8080 CALL/RET loop A=15", r.stdout)
        self.assertIn("PASS 8080 PUSH/POP/DAD/XCHG HL=1234 DE=5678", r.stdout)
        self.assertIn("PASS 8080 DAA", r.stdout)
        self.assertIn("PASS sequencer", r.stdout)
        self.assertIn("PASS mandelbrot", r.stdout)

    def test_8080_headless_ppm(self):
        with tempfile.TemporaryDirectory() as td:
            out = os.path.join(td, "vram.ppm")
            a = last_json(run(["--demo", "8080", "--headless", "--frames", "12", "--out", out]))
            self.assertEqual(a["demo"], "8080")
            self.assertEqual(a["frames"], 12)
            self.assertGreater(a["steps_per_frame"], 10000)
            self.assertEqual(a["vram_sum"], 913920)   # sum of (L^H^D) over 7168 bytes, 4 full 0..255 cycles
            w, h, body = read_ppm(out)
            self.assertEqual((w, h), (224, 256))
            self.assertGreater(len(set(body[::211])), 5, "emulator frame should not be flat")
            b = last_json(run(["--demo", "8080", "--headless", "--frames", "12"]))
            self.assertEqual(a["hash"], b["hash"])

    def test_sequencer_wav(self):
        with tempfile.TemporaryDirectory() as td:
            out = os.path.join(td, "seq.wav")
            a = last_json(run(["--demo", "seq", "--headless", "--bars", "2", "--out", out]))
            self.assertEqual(a["demo"], "seq")
            self.assertEqual(a["samples"], 2 * 16 * 5512)
            self.assertEqual(a["sample_rate"], 44100)
            self.assertTrue(4000 < a["out_peak"] <= 32767)
            self.assertGreater(a["out_rms"], 500.0)
            data = open(out, "rb").read()
            self.assertEqual(data[:4], b"RIFF")
            self.assertEqual(data[8:12], b"WAVE")
            self.assertEqual(data[12:16], b"fmt ")
            fmt, ch, sr, br, align, bits = struct.unpack("<HHIIHH", data[20:36])
            self.assertEqual((fmt, ch, sr, align, bits), (1, 1, 44100, 2, 16))
            self.assertEqual(data[36:40], b"data")
            dsize = struct.unpack("<I", data[40:44])[0]
            self.assertEqual(dsize, a["samples"] * 2)
            self.assertEqual(len(data), 44 + dsize)
            pcm = struct.unpack("<%dh" % a["samples"], data[44:])
            self.assertGreater(max(pcm), 4000)
            self.assertLess(min(pcm), 0)
            self.assertGreater(len(set(pcm)), 500)
            b = last_json(run(["--demo", "seq", "--headless", "--bars", "2"]))
            self.assertEqual(a["hash"], b["hash"])

    def test_mandelbrot_ppm(self):
        with tempfile.TemporaryDirectory() as td:
            out = os.path.join(td, "m.ppm")
            a = last_json(run(["--demo", "mandel", "--headless", "--out", out, "--iter", "128"]))
            self.assertEqual(a["demo"], "mandel")
            self.assertEqual((a["width"], a["height"]), (320, 240))
            self.assertLess(a["escaped"], 320 * 240 * 9 // 10)
            self.assertGreater(a["escaped"], 320 * 240 // 10)
            w, h, body = read_ppm(out)
            self.assertEqual((w, h), (320, 240))
            # pixel at the edge of the set is not part of the set (colored)
            self.assertNotEqual(body[0:3], b"\x00\x00\x00")
            self.assertGreater(len(set(body[::101])), 50)
            b = last_json(run(["--demo", "mandel", "--headless", "--iter", "128"]))
            self.assertEqual(a["hash"], b["hash"])
            z = last_json(run(["--demo", "mandel", "--headless", "--zoom", "32", "--iter", "128"]))
            self.assertNotEqual(a["hash"], z["hash"])

    def test_raylib_cplus_classes(self):
        """The window/audio layer is raylib through Modern C+ classes with drop()."""
        src_dir = os.path.join(PROJ, "src")
        self.assertFalse(os.path.exists(os.path.join(src_dir, "mac_window.m")))
        self.assertTrue(os.path.exists(os.path.join(src_dir, "raylib_cplus.hp")))
        hdr = open(os.path.join(src_dir, "raylib_cplus.hp")).read()
        for cls in ["class RlWindow", "class RlAudio", "class RlTexture", "class RlSound"]:
            self.assertIn(cls, hdr)
        self.assertIn("void drop(void)", hdr)
        main = open(os.path.join(src_dir, "main.cp")).read()
        self.assertIn("RlWindow win = RlWindow(", main)
        self.assertNotIn("RL_WINDOW(", main)


if __name__ == "__main__":
    unittest.main()
