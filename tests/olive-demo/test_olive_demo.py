#!/usr/bin/env python3
"""End-to-end tests for the olive.c demos (still frames, examples, SDL3)."""
import hashlib
import os
import subprocess
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "apps-desktop", "olive-demo")
BIN = os.path.join(PROJ, "bin")

EXPECTED = {
    "triangle_demo": "8c7784763ad0558d1783830f7116e01ad7f2036fa394f11018069ad0d001977d",
    "lines_demo": "4f4d04e1e2b7b93705190dbf293544fec6f050e1307ab48ef536834b0f653a01",
    "text_demo": "ab67abddecceb6379b16c14aa402c016305de90116e6ba12c83f9250c36f1ea3",
    "squish_demo": "7c520a2b28d812eadb857a5a484a3ca8af734c673e7dd5a1a4c970c71d77c18c",
}
PPM = {
    "triangle_demo": "frame.ppm",
    "lines_demo": "lines.ppm",
    "text_demo": "text.ppm",
    "squish_demo": "squish.ppm",
}


def ensure_built():
    if not os.path.exists(os.path.join(BIN, "triangle_demo")):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class OliveTests(unittest.TestCase):
    def test_still_frames(self):
        ensure_built()
        with tempfile.TemporaryDirectory() as tmp:
            os.makedirs(os.path.join(tmp, "out"), exist_ok=True)
            for name, sha in EXPECTED.items():
                r = subprocess.run([os.path.join(BIN, name)], cwd=tmp,
                                   stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                   text=True, timeout=60)
                self.assertEqual(r.returncode, 0, f"{name}: {r.stdout[-800:]}")
                ppm = os.path.join(tmp, "out", PPM[name])
                self.assertTrue(os.path.exists(ppm), f"{name} wrote no {PPM[name]}")
                with open(ppm, "rb") as f:
                    data = f.read()
                self.assertEqual(data[:2], b"P6")
                self.assertEqual(len(data), 230415)
                self.assertEqual(hashlib.sha256(data).hexdigest(), sha, name)

    def test_sdl_demo(self):
        ensure_built()
        exe = os.path.join(BIN, "olive_sdl_demo")
        if not os.path.exists(exe):
            self.skipTest("SDL3 missing; olive_sdl_demo not built")
        with tempfile.TemporaryDirectory() as tmp:
            os.makedirs(os.path.join(tmp, "out"), exist_ok=True)
            r = subprocess.run([exe], cwd=tmp,
                               env=dict(os.environ, SDL_VIDEODRIVER="dummy",
                                        OLIVE_SDL_PROOF="1"),
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, timeout=60)
            self.assertEqual(r.returncode, 0, r.stdout[-800:])
            self.assertIn("OLIVE_SDL frames=4", r.stdout)
            bmp = os.path.join(tmp, "out", "olive_sdl_real.bmp")
            self.assertTrue(os.path.exists(bmp), "olive_sdl_real.bmp was not written")
            with open(bmp, "rb") as f:
                self.assertEqual(f.read(2), b"BM")
                self.assertEqual(os.path.getsize(bmp), 921654)


if __name__ == "__main__":
    unittest.main()
