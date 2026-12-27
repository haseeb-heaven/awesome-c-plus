"""End-to-end tests for doom-cplus: the Modern C+ DOOM (shareware episode 1) port.

Builds the release binary, then runs the deterministic proof/autoplay path of
the real engine against the shareware doom1.wad v1.9 (MD5
f0cefca49926d00903cf57551d901abe). The WAD is looked up from DOOM_WAD, the
project folder, the repository root and ~/.capy/work; if it is not found it is
downloaded from a public shareware mirror and its MD5 verified. When no WAD can
be obtained (offline), the WAD-dependent tests skip and the suite still proves
the build, engine startup and the SKIP path.
"""
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
import urllib.request

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
PROJ = os.path.join(ROOT, "games", "doom-cplus")
BIN = os.path.join(PROJ, "bin", "doom-cplus")
DIST = os.path.join(PROJ, "dist", "doom-cplus-macos-arm64")
WAD_MD5 = "f0cefca49926d00903cf57551d901abe"
WAD_SIZE = 4196020
MIRRORS = [
    "https://silicon-pirates.com/doom/doom1.wad",
]
PROOF_RE = re.compile(
    r"DOOM_CPLUS proof tics=(\d+) frames=(\d+) map=(\d+) mode=(\d+) hp=(-?\d+) "
    r"kills=(\d+)/(\d+) items=(\d+) secrets=(\d+) audio_peak=([0-9.]+) "
    r"audio_frames=(\d+) ms=([0-9.]+) tps=([0-9.]+) x=([-0-9.]+) y=([-0-9.]+) a=([-0-9.]+)"
)


def run(args, wad=None, timeout=120):
    env = dict(os.environ)
    if wad is None:
        env.pop("DOOM_WAD", None)
    else:
        env["DOOM_WAD"] = wad
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout, env=env)


def md5(path):
    h = hashlib.md5()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def ensure_built():
    if not os.path.exists(BIN):
        subprocess.run(["bash", os.path.join(PROJ, "build.sh")], check=True, capture_output=True, text=True)
    assert os.path.exists(BIN), "doom-cplus binary missing after build"


def wad_candidates():
    out = []
    env = os.environ.get("DOOM_WAD")
    if env:
        out.append(env)
    out += [
        os.path.join(PROJ, "doom1.wad"),
        os.path.join(ROOT, "doom1.wad"),
        os.path.expanduser("~/.capy/work/doom1.wad"),
    ]
    return out


_wad_cache = {"tried": False, "path": None, "source": None}


def find_wad():
    """Return (path, source) of a verified shareware doom1.wad, or (None, reason)."""
    if _wad_cache["tried"]:
        return _wad_cache["path"], _wad_cache["source"]
    _wad_cache["tried"] = True
    for cand in wad_candidates():
        if os.path.isfile(cand) and os.path.getsize(cand) == WAD_SIZE and md5(cand) == WAD_MD5:
            _wad_cache["path"], _wad_cache["source"] = cand, "local:" + cand
            return _wad_cache["path"], _wad_cache["source"]
    for url in MIRRORS:
        try:
            tmp = os.path.join(tempfile.gettempdir(), "doom-cplus-test-doom1.wad")
            urllib.request.urlretrieve(url, tmp)
            if os.path.getsize(tmp) == WAD_SIZE and md5(tmp) == WAD_MD5:
                dst = os.path.join(PROJ, "doom1.wad")
                try:
                    shutil.copyfile(tmp, dst)
                except OSError:
                    dst = tmp
                _wad_cache["path"], _wad_cache["source"] = dst, "mirror:" + url
                return _wad_cache["path"], _wad_cache["source"]
        except Exception:
            continue
    return None, "doom1.wad absent and mirror unreachable"


def parse_proof(stdout):
    m = PROOF_RE.search(stdout)
    assert m, "no DOOM_CPLUS proof line in output:\n" + stdout
    keys = ["tics", "frames", "map", "mode", "hp", "kills", "total_kills", "items",
            "secrets", "audio_peak", "audio_frames", "ms", "tps", "x", "y", "a"]
    return dict(zip(keys, m.groups()))


class BuildAndStartupTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()

    def test_binary_and_dist_present(self):
        self.assertTrue(os.access(BIN, os.X_OK), "release binary not executable")
        self.assertGreater(os.path.getsize(BIN), 50_000)
        if sys.platform != "darwin":
            self.skipTest("dist/doom-cplus-macos-arm64 is the committed macOS release binary")
        if DIST in (None, "") or not os.path.exists(DIST):
            self.skipTest("dist binary not staged on this platform")
        self.assertEqual(os.path.getsize(BIN), os.path.getsize(DIST))
        with open(BIN, "rb") as a, open(DIST, "rb") as b:
            self.assertEqual(hashlib.sha256(a.read()).hexdigest(), hashlib.sha256(b.read()).hexdigest())

    def test_skip_path_without_wad(self):
        r = run(["--proof", "--steps", "20"], wad="/nonexistent/doom1.wad")
        self.assertEqual(r.returncode, 3, r.stdout + r.stderr)
        self.assertIn("DOOM_CPLUS SKIP doom1.wad not found", r.stdout)

    def test_rejects_non_iwad(self):
        with tempfile.NamedTemporaryFile(suffix=".wad", delete=False) as f:
            f.write(b"NOPE" + b"\0" * 64)
            bad = f.name
        try:
            r = run(["--proof", "--steps", "5"], wad=bad)
            self.assertEqual(r.returncode, 2, r.stdout + r.stderr)
            self.assertIn("not an IWAD", r.stderr)
        finally:
            os.unlink(bad)


class WadTests(unittest.TestCase):
    wad = None

    @classmethod
    def setUpClass(cls):
        ensure_built()
        path, src = find_wad()
        cls.wad, cls.wad_source = path, src
        if not path:
            raise unittest.SkipTest("WAD unavailable: " + src)
        assert md5(path) == WAD_MD5, "WAD MD5 mismatch for " + path

    def test_wad_is_shareware_v19(self):
        self.assertEqual(md5(self.wad), WAD_MD5)
        self.assertEqual(os.path.getsize(self.wad), WAD_SIZE)

    def test_deterministic_proof_map1(self):
        with tempfile.TemporaryDirectory() as td:
            shot = os.path.join(td, "shot.ppm")
            r1 = run(["--proof", "--steps", "1000", "--shot", shot], wad=self.wad)
            r2 = run(["--proof", "--steps", "1000"], wad=self.wad)
            self.assertEqual(r1.returncode, 0, r1.stdout + r1.stderr)
            self.assertEqual(r2.returncode, 0, r2.stdout + r2.stderr)
            p1, p2 = parse_proof(r1.stdout), parse_proof(r2.stdout)
            self.assertEqual(p1["tics"], "1000")
            self.assertEqual(p1["frames"], "1000")
            self.assertEqual(p1["map"], "1")
            self.assertEqual(p1["mode"], "2")
            self.assertGreater(int(p1["kills"]), 0, "autoplay bot killed nothing on E1M1")
            self.assertGreater(int(p1["total_kills"]), 0)
            self.assertGreater(float(p1["audio_peak"]), 0.05, "synth audio is silent")
            self.assertGreater(int(p1["audio_frames"]), 500)
            self.assertGreater(float(p1["tps"]), 20.0)
            # deterministic: identical gameplay state on a second run
            for k in ("kills", "total_kills", "hp", "audio_peak", "audio_frames", "x", "y", "a"):
                self.assertEqual(p1[k], p2[k], f"{k} differs between identical runs")
            # captured framebuffer: 320x200 P6 PPM with real rendered content
            with open(shot, "rb") as f:
                hdr = f.read(15)
                self.assertTrue(hdr.startswith(b"P6\n320 200\n255\n"), hdr[:16])
                body = f.read()
            self.assertEqual(len(body), 320 * 200 * 3)
            colors = len({body[i:i + 3] for i in range(0, len(body), 3)})
            self.assertGreater(colors, 64, "framebuffer looks blank")
            self.assertGreater(len(set(body)), 16)

    def test_all_nine_maps_load(self):
        for lv in range(2, 10):
            r = run(["--proof", "--steps", "300", "--level", str(lv)], wad=self.wad)
            self.assertEqual(r.returncode, 0, f"map {lv}: {r.stdout}{r.stderr}")
            p = parse_proof(r.stdout)
            self.assertEqual(p["map"], str(lv))
            self.assertEqual(p["mode"], "2")
            self.assertEqual(p["tics"], "300")
            self.assertGreater(int(p["total_kills"]), 0, f"map {lv} has no monsters")

    def test_recording_frames(self):
        with tempfile.TemporaryDirectory() as td:
            r = run(["--proof", "--steps", "200", "--record", td, "--rec-start", "0", "--rec-end", "12"], wad=self.wad)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            # the recorder dumps every second tic: steps 0,2,4,6,8,10
            cells = sorted(f for f in os.listdir(td) if f.endswith(".ppm"))
            self.assertEqual(len(cells), 6, cells)
            for f in cells:
                self.assertEqual(os.path.getsize(os.path.join(td, f)), 15 + 320 * 200 * 3)


if __name__ == "__main__":
    unittest.main(verbosity=2)
