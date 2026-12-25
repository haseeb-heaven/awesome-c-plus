#!/usr/bin/env python3
"""End-to-end tests for the stb image and text demos."""
import os
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "apps-desktop", "stb-demos")
BIN = os.path.join(PROJ, "bin")


def ensure_built():
    if not os.path.exists(os.path.join(BIN, "image_lab")):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class StbDemoTests(unittest.TestCase):
    def test_image_lab(self):
        ensure_built()
        os.makedirs(os.path.join(PROJ, "screenshots"), exist_ok=True)
        r = subprocess.run([os.path.join(BIN, "image_lab")], cwd=PROJ,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout[-1500:])
        self.assertIn("IMAGE_LAB", r.stdout)

    def test_text_poster(self):
        ensure_built()
        os.makedirs(os.path.join(PROJ, "screenshots"), exist_ok=True)
        r = subprocess.run([os.path.join(BIN, "text_poster")], cwd=PROJ,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout[-1500:])
        self.assertTrue("TEXT_POSTER" in r.stdout, r.stdout[-1500:])


if __name__ == "__main__":
    unittest.main()
