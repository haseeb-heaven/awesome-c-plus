#!/usr/bin/env python3
"""End-to-end tests for the C+ media proof apps."""
import os
import subprocess
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
PROJ = os.path.join(ROOT, "apps-desktop", "media-proofs")
BIN = os.path.join(PROJ, "bin")
APPS = {
    "image_proof": "IMAGE_PROOF",
    "text_proof": "TEXT_PROOF",
    "audio_proof": "AUDIO_PROOF",
    "video_proof": "VIDEO_PROOF",
}


def ensure_built():
    if not os.path.exists(os.path.join(BIN, "image_proof")):
        subprocess.run(["bash", "build.sh"], cwd=PROJ, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


class MediaProofTests(unittest.TestCase):
    def test_proofs(self):
        ensure_built()
        os.makedirs(os.path.join(PROJ, "out"), exist_ok=True)
        for name, marker in APPS.items():
            exe = os.path.join(BIN, name)
            if not os.path.exists(exe):
                continue
            r = subprocess.run([exe], cwd=PROJ, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, timeout=180)
            self.assertEqual(r.returncode, 0, f"{name}: {r.stdout[-1500:]}")
            self.assertIn(marker, r.stdout, name)


if __name__ == "__main__":
    unittest.main()
