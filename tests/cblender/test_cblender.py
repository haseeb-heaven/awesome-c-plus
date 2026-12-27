"""End-to-end tests for cblender (C+ 3D modelling and rendering app).

Runs the built binary only: CLI commands, the .cbs script runner, the software
rasterizer, the BVH ray tracer, OBJ/JSON round-trips, negative inputs and a
real SDL3 GUI session (macOS). Zero network access.
"""
import json
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib
from pathlib import Path
import sys as _sys
import os as _os
_sys.path.insert(0, _os.path.dirname(_os.path.dirname(_os.path.abspath(__file__))))
from desktop_gate import skip_if_locked, require_desktop

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cblender"
BIN = PROJECT / "bin" / "cblender"
DIST = PROJECT / "dist" / "cblender-macos-arm64"
WINID = Path.home() / ".capy" / "work" / "tools" / "winid"
GOLDEN = Path(__file__).resolve().parent / "golden"


def setUpModule():
    if os.environ.get("CBLENDER_SKIP_BUILD") == "1" and BIN.exists():
        return
    res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
    if res.returncode != 0:
        raise RuntimeError(f"build.sh failed:\n{res.stdout}\n{res.stderr}")


def run(*args, timeout=120, cwd=None):
    return subprocess.run([str(BIN), *map(str, args)], capture_output=True, text=True, timeout=timeout, cwd=cwd)


def write_script(tmp, text, name="s.cbs"):
    p = Path(tmp) / name
    p.write_text(text)
    return p


def read_png(path):
    """Minimal PNG reader for the 8-bit RGB files cblender writes."""
    data = Path(path).read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "bad PNG signature"
    pos = 8
    idat = b""
    w = h = None
    while pos < len(data):
        ln = struct.unpack(">I", data[pos:pos + 4])[0]
        typ = data[pos + 4:pos + 8]
        body = data[pos + 8:pos + 8 + ln]
        pos += 12 + ln
        if typ == b"IHDR":
            w, h, bd, ct = struct.unpack(">IIBB", body[:10])
            assert bd == 8 and ct == 2, "expected 8-bit RGB PNG"
        elif typ == b"IDAT":
            idat += body
        elif typ == b"IEND":
            break
    raw = zlib.decompress(idat)
    stride = w * 3 + 1
    assert len(raw) == stride * h, "unexpected raw size"
    pixels = []
    for y in range(h):
        assert raw[y * stride] == 0, "expected filter type 0"
        row = raw[y * stride + 1:(y + 1) * stride]
        pixels.append([(row[x * 3], row[x * 3 + 1], row[x * 3 + 2]) for x in range(w)])
    return w, h, pixels


def pixel_hash(pixels):
    return hash(tuple(tuple(row) for row in pixels))


def info_lines(stdout):
    return [ln.strip() for ln in stdout.splitlines() if ln.strip().startswith("[")]


def parse_kv(line):
    out = {}
    for tok in line.split():
        if "=" in tok:
            k, v = tok.split("=", 1)
            out[k] = v
    return out


class CliTest(unittest.TestCase):
    def test_binary_and_release(self):
        self.assertTrue(BIN.exists(), "build.sh must produce bin/cblender")
        self.assertGreater(BIN.stat().st_size, 50_000)
        self.assertTrue(DIST.exists(), f"missing release binary {DIST}")

    def test_help(self):
        r = run("--help")
        self.assertEqual(r.returncode, 0)
        for word in ("render", "viewport", "script", "export-obj", "import-obj", "selftest", "bench", "--version"):
            self.assertIn(word, r.stdout)
        self.assertIn("Tab edit mode", r.stdout)

    def test_version(self):
        r = run("--version")
        self.assertEqual(r.returncode, 0)
        self.assertIn("cblender 1.0.0", r.stdout)
        self.assertIn("C+", r.stdout)

    def test_selftest(self):
        r = run("--selftest", timeout=120)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("SELFTEST PASS 18/18", r.stdout)
        self.assertEqual(r.stdout.count("ok"), 18)
        self.assertNotIn("FAIL", r.stdout)

    def test_negative_unknown_command_and_bad_option(self):
        r = run("frobnicate")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown command", r.stderr)
        r = run("render", "--bogus")
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown option", r.stderr)

    def test_studio_scene_info(self):
        with tempfile.TemporaryDirectory() as tmp:
            scene = Path(tmp) / "studio.json"
            r = run("studio", scene)
            self.assertEqual(r.returncode, 0, r.stderr)
            data = json.loads(scene.read_text())
            self.assertEqual(data["name"], "studio")
            self.assertEqual(len(data["objects"]), 4)
            self.assertEqual(len(data["lights"]), 3)
            self.assertEqual(len(data["camera"]["pos"]), 3)
            r = run("info", scene)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("scene studio: 4 objects, 5 materials, 3 lights", r.stdout)
            lines = info_lines(r.stdout)
            self.assertEqual(len(lines), 4)
            cube = [ln for ln in lines if "Cube" in ln][0]
            self.assertIn("verts=8 faces=6 closed=1 oriented=1", cube)
            self.assertIn("volume=5.8320", cube)
            sphere = [ln for ln in lines if "Sphere" in ln][0]
            self.assertIn("closed=1 oriented=1", sphere)
            self.assertIn("camera pos=", r.stdout)

    def test_info_negative(self):
        r = run("info", "/no/such/scene.json")
        self.assertEqual(r.returncode, 1)
        self.assertIn("cannot read", r.stderr)
        with tempfile.TemporaryDirectory() as tmp:
            bad = Path(tmp) / "bad.json"
            bad.write_text("{ not json")
            r = run("info", bad)
            self.assertEqual(r.returncode, 1)
            self.assertGreater(len(r.stderr.strip()), 10)


class ScriptTest(unittest.TestCase):
    def test_primitives_and_info(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = write_script(tmp, """
new cube 2
new sphere 1 24 12
new plane 4 2
new cylinder 1 2 24
new cone 1 2 24
new torus 1 0.35 24 12
info
""")
            r = run("script", s)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("new Cube index=0 verts=8 faces=6", r.stdout)
            self.assertIn("new Sphere index=1 verts=266 faces=288", r.stdout)
            self.assertIn("new Plane index=2 verts=9 faces=4", r.stdout)
            self.assertIn("new Cylinder index=3 verts=50 faces=72", r.stdout)
            self.assertIn("new Cone index=4 verts=26 faces=48", r.stdout)
            self.assertIn("new Torus index=5 verts=288 faces=288", r.stdout)
            lines = info_lines(r.stdout)
            self.assertEqual(len(lines), 6)
            for ln in lines:
                if ln.startswith("[2]"):
                    self.assertIn("closed=0", ln)  # an open plane is honest about it
                else:
                    self.assertIn("closed=1 oriented=1", ln)
            self.assertIn("script ok:", r.stdout)

    def test_extrude_bevel_chamfer(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = write_script(tmp, """
new cube 2
face 0
extrude 0.5
face 4
bevel 0.2 0.1
new cube 2
verts 0 1
chamfer 0.2
info
""")
            r = run("script", s)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            m = re.search(r"extrude selected=1 sides=4 verts=12 faces=10 volume=([0-9.]+)", r.stdout)
            self.assertIsNotNone(m, r.stdout)
            self.assertAlmostEqual(float(m.group(1)), 10.0, places=3)  # 8 + 2x2x0.5
            m = re.search(r"bevel selected=1 rim=4 verts=16 faces=14 volume=([0-9.]+)", r.stdout)
            self.assertIsNotNone(m, r.stdout)
            self.assertGreater(float(m.group(1)), 10.0)
            m = re.search(r"chamfer corners=2 verts=(\d+) faces=(\d+) volume=([0-9.]+)", r.stdout)
            self.assertIsNotNone(m, r.stdout)
            self.assertLess(int(m.group(1)), 14)  # the shared edge cut points are welded
            self.assertEqual(int(m.group(2)), 8)  # 6 cube faces + 2 corner caps
            self.assertAlmostEqual(float(m.group(3)), 8.0 - 2 * (0.4 ** 3) / 6.0, places=1)
            lines = info_lines(r.stdout)
            self.assertIn("closed=1 oriented=1", lines[0])
            self.assertIn("closed=1 oriented=1", lines[1])

    def test_move_scale_rotate_and_material(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = write_script(tmp, """
new cube 2
move 1 2 3
rotate 0 45 0
scale 2 1 1
color 0.8 0.2 0.1 0.5 64
move 0.5 0 0
info
name Hero
save scene.json
""")
            r = run("script", s, cwd=tmp)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("color material=Cube_mat rgb=(0.80,0.20,0.10)", r.stdout)
            ln = info_lines(r.stdout)[0]
            self.assertIn("pos=(1.500,2.000,3.000)", ln)
            self.assertIn("rot=(0.0,45.0,0.0)", ln)
            self.assertIn("scale=(2.00,1.00,1.00)", ln)
            self.assertIn("material=Cube_mat", ln)
            data = json.loads((Path(tmp) / "scene.json").read_text())
            self.assertEqual(data["objects"][0]["name"], "Hero")
            alb = data["materials"][-1]["albedo"]
            self.assertAlmostEqual(alb[0], 0.8, places=3)
            self.assertAlmostEqual(data["materials"][-1]["specular"], 0.5, places=3)

    def test_move_scale_rotate_selection(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = write_script(tmp, """
new cube 2
face 4
movev 0 1 0
scalev 0.5 1 1
rotatev 0 45 0
save sel.json
""")
            r = run("script", s, cwd=tmp)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("movev verts=4", r.stdout)
            data = json.loads((Path(tmp) / "sel.json").read_text())
            pos = data["objects"][0]["positions"]
            ys = pos[1::3]
            # top ring (y = 1) was lifted to y = 2, bottom stays at -1
            self.assertEqual(sum(1 for y in ys if y > 1.5), 4)
            self.assertEqual(sum(1 for y in ys if y < -0.5), 4)

    def test_delete_faces(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = write_script(tmp, """
new cube 2
face 0 5
deletef
info
""")
            r = run("script", s)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("deletef verts=8 faces=4", r.stdout)
            self.assertIn("closed=0", info_lines(r.stdout)[0])

    def test_undo_redo_script(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = write_script(tmp, """
new cube 2
move 1 0 0
move 1 0 0
undo
undo
info
redo
info
""")
            r = run("script", s)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("undo depth=3 redo=1 objects=1", r.stdout)
            self.assertIn("undo depth=2 redo=2 objects=1", r.stdout)
            self.assertIn("redo depth=3 redo=1 objects=1", r.stdout)
            lines = info_lines(r.stdout)
            self.assertIn("pos=(0.000,0.000,0.000)", lines[0])
            self.assertIn("pos=(1.000,0.000,0.000)", lines[1])

    def test_negative_script_errors(self):
        cases = [
            ("new pyramid 2", "unknown shape"),
            ("new cube 2\nface 99", "index out of range"),
            ("new cube 2\nextrude 1", "select faces first"),
            ("new cube 2\nface 0\nbevel 1.5 0.1", "thickness"),
            ("new cube 2\nverts 0\nchamfer 0", "fraction"),
            ("new cube 2\nmove 1 2", "expected 3 number"),
            ("new cube 2\nselect nope", "no such object"),
            ("undo", "nothing to undo"),
            ("new cube 2\nredo", "nothing to redo"),
            ("bogus command", "unknown command"),
            ("new cube 2\nscale 0 1 1", "non-zero"),
            ("new cube 2\nmaterial nope", "unknown material"),
            ("load /no/such/file.json", "cannot read"),
            ("new cube 2\ncolor 1 0 0\ncolor 0 1 0\ncolor 0 0 1\ncolor 1 1 0\ncolor 0 0 0\ncolor 1 0 1\ncolor 1 1 1\ncolor 0.5 0.5 0.5\ncolor 0.2 0.2 0.2\ncolor 0.3 0.3 0.3\ncolor 0.4 0.4 0.4\ncolor 0.6 0.6 0.6\ncolor 0.7 0.7 0.7\ncolor 0.8 0.8 0.8\ncolor 0.9 0.9 0.9\ncolor 0.1 0.1 0.1\ncolor 0.2 0.3 0.4\ncolor 0.4 0.3 0.2\ncolor 0.5 0.6 0.7\ncolor 0.8 0.9 0.1\ncolor 0.1 0.9 0.8\ncolor 0.3 0.9 0.2\ncolor 0.9 0.2 0.3\ncolor 0.2 0.3 0.9\ncolor 0.5 0.1 0.9\ncolor 0.9 0.1 0.5\ncolor 0.4 0.7 0.2\ncolor 0.2 0.7 0.4\ncolor 0.7 0.4 0.2\ncolor 0.2 0.4 0.7\ncolor 0.7 0.2 0.4\ncolor 0.4 0.2 0.7\ncolor 0.5 0.5 0.5", "too many materials"),
        ]
        with tempfile.TemporaryDirectory() as tmp:
            for i, (text, needle) in enumerate(cases):
                s = write_script(tmp, text, f"neg{i}.cbs")
                r = run("script", s)
                self.assertEqual(r.returncode, 1, f"case {i} should fail: {text!r}\n{r.stdout}")
                self.assertIn(needle, r.stderr, f"case {i}: {r.stderr}")

    def test_negative_face_command_bounds(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = write_script(tmp, "new cube 2\nface -1\n")
            r = run("script", s)
            self.assertEqual(r.returncode, 1)
            self.assertIn("face: index out of range", r.stderr)


class ObjTest(unittest.TestCase):
    def test_obj_roundtrip_script(self):
        with tempfile.TemporaryDirectory() as tmp:
            s = write_script(tmp, """
new cube 2
color 0.9 0.2 0.1
move 3 4 5
export-obj cube.obj
""")
            r = run("script", s, cwd=tmp)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertRegex(r.stdout, r"export-obj file=cube\.obj faces=6")
            text = (Path(tmp) / "cube.obj").read_text()
            self.assertIn("o Cube", text)
            self.assertEqual(text.count("\nv "), 8)
            self.assertEqual(text.count("\nvn "), 8)
            self.assertEqual(text.count("\nf "), 6)
            # world-space export: x spans 2..4 around pos.x = 3
            xs = [float(ln.split()[1]) for ln in text.splitlines() if ln.startswith("v ")]
            self.assertAlmostEqual(min(xs), 2.0, places=3)
            self.assertAlmostEqual(max(xs), 4.0, places=3)

            # import back into an empty scene via the script runner
            s2 = write_script(tmp, "import-obj cube.obj Reimported\ninfo\nsave re.json\n", "s2.cbs")
            r = run("script", s2, cwd=tmp)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("import-obj object=0 name=Reimported verts=8 faces=6", r.stdout)
            ln = info_lines(r.stdout)[0]
            self.assertIn("closed=1 oriented=1", ln)
            self.assertIn("volume=8.0000", ln)
            self.assertIn("bounds min=(2.000,3.000,4.000) max=(4.000,5.000,6.000)", r.stdout)

    def test_obj_cli_import_and_export(self):
        with tempfile.TemporaryDirectory() as tmp:
            obj = Path(tmp) / "tri.obj"
            obj.write_text("# pyramid\nv 0 0 0\nv 1 0 0\nv 0 1 0\nv 0 0 1\nf 1 3 2\nf 1 2 4\nf 2 3 4\nf 3 1 4\n")
            scene = Path(tmp) / "pyramid.json"
            r = run("import-obj", obj, scene, "--name", "Tetra")
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("imported Tetra: 4 verts, 4 faces", r.stdout)
            data = json.loads(scene.read_text())
            self.assertEqual(data["objects"][0]["name"], "Tetra")
            self.assertEqual(len(data["lights"]), 2)
            out = Path(tmp) / "out.obj"
            r = run("export-obj", scene, out)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertIn("(4 faces)", r.stdout)
            self.assertIn("o Tetra", out.read_text())
            r = run("export-obj", scene, out, "--object", "Nope")
            self.assertEqual(r.returncode, 1)
            self.assertIn("no object named", r.stderr)

    def test_obj_negative(self):
        with tempfile.TemporaryDirectory() as tmp:
            bad = Path(tmp) / "bad.obj"
            bad.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 9\n")
            r = run("import-obj", bad, Path(tmp) / "x.json")
            self.assertEqual(r.returncode, 1)
            self.assertIn("bad face", r.stderr)
            empty = Path(tmp) / "empty.obj"
            empty.write_text("v 0 0 0\nv 1 0 0\nv 0 1 0\n")
            r = run("import-obj", empty, Path(tmp) / "y.json")
            self.assertEqual(r.returncode, 1)
            self.assertIn("no faces found", r.stderr)
            r = run("import-obj", Path(tmp) / "missing.obj", Path(tmp) / "z.json")
            self.assertEqual(r.returncode, 1)


class RenderTest(unittest.TestCase):
    def _studio(self, tmp):
        scene = Path(tmp) / "studio.json"
        r = run("studio", scene)
        self.assertEqual(r.returncode, 0, r.stderr)
        return scene

    def test_ray_render_png(self):
        with tempfile.TemporaryDirectory() as tmp:
            scene = self._studio(tmp)
            a = Path(tmp) / "a.png"
            b = Path(tmp) / "b.png"
            r = run("render", scene, a, "--width", 200, "--height", 150, "--samples", 1)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("200x150", r.stdout)
            self.assertIn("raytrace+bvh", r.stdout)
            r = run("render", scene, b, "--width", 200, "--height", 150, "--samples", 1)
            self.assertEqual(r.returncode, 0)
            self.assertEqual(a.read_bytes(), b.read_bytes(), "ray tracer must be deterministic")
            w, h, px = read_png(a)
            self.assertEqual((w, h), (200, 150))
            flat = [c for row in px for c in row]
            # sky at the top, a bright lit floor below, shadows give dark pixels
            self.assertLess(sum(px[2][x][2] for x in range(20, 180)) / 160, 120)
            self.assertGreater(sum(px[h - 20][x][0] for x in range(20, 180)) / 160, 40)
            self.assertGreater(len(set(flat)), 500, "render should have rich shading, not flat fills")
            # the ember cube is the strongest red region in the left half
            reds = sum(1 for y in range(h) for x in range(w // 2) if px[y][x][0] > px[y][x][1] + 60)
            self.assertGreater(reds, 100, "expected red cube pixels")
            # the teal sphere is the strongest cyan region in the centre
            cyans = sum(1 for y in range(h) for x in range(w) if px[y][x][2] > px[y][x][0] + 60 and px[y][x][1] > px[y][x][0] + 40)
            self.assertGreater(cyans, 100, "expected teal sphere pixels")

    def test_bvh_matches_bruteforce(self):
        with tempfile.TemporaryDirectory() as tmp:
            scene = self._studio(tmp)
            a = Path(tmp) / "bvh.png"
            b = Path(tmp) / "naive.png"
            r1 = run("render", scene, a, "--width", 96, "--height", 72, "--samples", 1)
            r2 = run("render", scene, b, "--width", 96, "--height", 72, "--samples", 1, "--no-bvh")
            self.assertEqual(r1.returncode, 0, r1.stderr)
            self.assertEqual(r2.returncode, 0, r2.stderr)
            self.assertIn("raytrace", r2.stdout)
            self.assertNotIn("bvh", r2.stdout)
            self.assertEqual(a.read_bytes(), b.read_bytes(), "BVH and brute-force traversal must agree pixel for pixel")

    def test_viewport_modes(self):
        with tempfile.TemporaryDirectory() as tmp:
            scene = self._studio(tmp)
            hashes = {}
            for mode in ("shaded", "wire", "both"):
                out = Path(tmp) / f"{mode}.png"
                r = run("viewport", scene, out, "--width", 160, "--height", 120, "--mode", mode)
                self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
                self.assertIn(f"mode={mode}", r.stdout)
                w, h, px = read_png(out)
                self.assertEqual((w, h), (160, 120))
                hashes[mode] = pixel_hash(px)
            self.assertEqual(len(set(hashes.values())), 3, "shaded, wire and both must render differently")
            out = Path(tmp) / "raster.png"
            r = run("render", scene, out, "--width", 160, "--height", 120, "--raster")
            self.assertEqual(r.returncode, 0)
            self.assertIn("raster", r.stdout)
            self.assertEqual(out.read_bytes(), (Path(tmp) / "shaded.png").read_bytes())

    def test_golden_image(self):
        golden_png = GOLDEN / "ray_160x120.png"
        golden_json = GOLDEN / "scene.json"
        self.assertTrue(golden_png.exists(), "golden render missing")
        script = GOLDEN / "golden.cbs"
        with tempfile.TemporaryDirectory() as tmp:
            s = write_script(tmp, script.read_text().replace("{OUT}", tmp), "golden.cbs")
            r = run("script", s)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            gw, gh, gp = read_png(golden_png)
            w, h, px = read_png(Path(tmp) / "golden.png")
            self.assertEqual((w, h), (gw, gh))
            total = 0
            worst = 0
            for y in range(h):
                for x in range(w):
                    for c in range(3):
                        d = abs(px[y][x][c] - gp[y][x][c])
                        total += d
                        worst = max(worst, d)
            mean = total / (w * h * 3)
            self.assertLess(mean, 1.0, f"golden drift: mean abs diff {mean:.2f}")
            self.assertLessEqual(worst, 24, f"golden drift: worst pixel diff {worst}")
            # the stored golden reference scene must still load and match the live one
            data = json.loads((Path(tmp) / "golden.json").read_text())
            ref = json.loads(golden_json.read_text())
            self.assertEqual(len(data["objects"]), len(ref["objects"]))
            self.assertEqual([o["name"] for o in data["objects"]], [o["name"] for o in ref["objects"]])

    def test_render_negative(self):
        with tempfile.TemporaryDirectory() as tmp:
            scene = self._studio(tmp)
            r = run("render", scene, Path(tmp) / "x.png", "--width", "4")
            self.assertEqual(r.returncode, 2)
            self.assertIn("8..4096", r.stderr)
            r = run("render", Path(tmp) / "missing.json", Path(tmp) / "x.png")
            self.assertEqual(r.returncode, 1)
            r = run("render", scene)
            self.assertEqual(r.returncode, 2)
            r = run("viewport", scene, Path(tmp) / "x.png", "--mode", "neon")
            self.assertEqual(r.returncode, 2)
            r = run("render", scene, "/no/such/dir/x.png")
            self.assertEqual(r.returncode, 1)
            self.assertIn("cannot write", r.stderr)


class EndToEndTest(unittest.TestCase):
    def test_full_modelling_session(self):
        """Build a scene the way a user would: primitives, edits, light, camera,
        render, viewport, OBJ, save, undo/redo, reload."""
        with tempfile.TemporaryDirectory() as tmp:
            text = """
# build a little still life
new plane 10
color 0.22 0.24 0.28 0.05 8
new cube 1.6
color 0.85 0.25 0.15 0.45 64
move -1.2 0.8 0
rotate 0 30 0
face 4
bevel 0.22 0.12
face 4
extrude 0.45
new sphere 0.9 24 12
color 0.12 0.6 0.7 0.6 96
move 0.4 0.92 1.0
new torus 0.8 0.25 24 12
color 0.85 0.72 0.3 0.3 32
move 1.8 0.9 -0.3
light dir -0.45 -1 -0.35 1 0.95 0.88 0.8
light point 3.5 3 4 0.45 0.6 1 1.3
camera 4.6 3.4 6.2 0 0.7 0.2 38
save still.json
info
select Cube
face 4
extrude 0.2
undo
redo
save still.json
export-obj still.obj
render still_ray.png 240 180 1
viewport still_vp.png 240 180 shaded
viewport still_wire.png 240 180 wire
"""
            s = write_script(tmp, text)
            r = run("script", s, cwd=tmp, timeout=180)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("script ok:", r.stdout)
            self.assertIn("bevel selected=1 rim=4", r.stdout)
            self.assertIn("extrude selected=1 sides=4", r.stdout)
            self.assertIn("undo depth=", r.stdout)
            self.assertIn("redo depth=", r.stdout)
            all_lines = [ln.strip() for ln in r.stdout.splitlines()]
            hdr = max(i for i, ln in enumerate(all_lines) if ln.startswith("scene "))
            info = all_lines[hdr + 1:hdr + 5]
            self.assertEqual(len(info), 4)
            self.assertIn("Cube", info[1])
            self.assertIn("closed=1 oriented=1", info[1])
            self.assertIn("Torus", info[3])

            data = json.loads((Path(tmp) / "still.json").read_text())
            self.assertEqual([o["name"] for o in data["objects"]], ["Plane", "Cube", "Sphere", "Torus"])
            self.assertEqual(len(data["lights"]), 2)
            self.assertEqual(len(data["materials"]), 5)  # default + 4 colour materials
            for o in data["objects"]:
                self.assertEqual(len(o["positions"]) % 3, 0)
                for f in o["faces"]:
                    self.assertTrue(3 <= len(f) <= 16)

            w, h, px = read_png(Path(tmp) / "still_ray.png")
            self.assertEqual((w, h), (240, 180))
            w, h, px2 = read_png(Path(tmp) / "still_vp.png")
            self.assertEqual((w, h), (240, 180))
            self.assertNotEqual(pixel_hash(px), pixel_hash(px2))
            w, h, px3 = read_png(Path(tmp) / "still_wire.png")
            self.assertNotEqual(pixel_hash(px3), pixel_hash(px2))

            obj = (Path(tmp) / "still.obj").read_text()
            self.assertIn("o Cube", obj)
            self.assertIn("o Torus", obj)
            self.assertGreater(obj.count("\nf "), 500)

            # reload the saved scene through the CLI and render it again
            out = Path(tmp) / "reload.png"
            r = run("render", Path(tmp) / "still.json", out, "--width", 240, "--height", 180, "--samples", 1)
            self.assertEqual(r.returncode, 0, r.stderr)
            self.assertEqual(out.read_bytes(), (Path(tmp) / "still_ray.png").read_bytes(),
                             "reloaded scene must render identically")

            # and via a second script: load -> info -> edit -> save
            s2 = write_script(tmp, "load still.json\nselect Cube\nmove 0 0 0.5\nsave still2.json\ninfo\n", "s2.cbs")
            r = run("script", s2, cwd=tmp)
            self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
            self.assertIn("load objects=4", r.stdout)
            d2 = json.loads((Path(tmp) / "still2.json").read_text())
            self.assertAlmostEqual(d2["objects"][1]["pos"][2], data["objects"][1]["pos"][2] + 0.5, places=4)

    def test_bench_smoke(self):
        r = run("bench", "--iters", "2", "--width", "160", "--height", "120", timeout=180)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        out = {}
        for ln in r.stdout.splitlines():
            out.update(parse_kv(ln))
        for key in ("prim_gen_ms", "extrude_ms", "bevel_ms", "chamfer_ms", "undo_push_ms",
                    "obj_export_ms", "obj_import_ms", "raster_ms", "raster_fps",
                    "ray_bvh_ms", "ray_nobvh_ms", "ray_speedup", "ray_aa2_ms", "rays_per_sec"):
            self.assertIn(key, out, f"bench output missing {key}")
        self.assertGreater(float(out["raster_fps"]), 5.0)
        self.assertGreater(float(out["ray_speedup"]), 1.0, "BVH should beat brute force on the studio scene")
        self.assertEqual(int(out["obj_import_faces"]), int(out["scene_faces"]))
        self.assertGreater(int(out["scene_triangles"]), 1000)


@unittest.skipUnless(sys.platform == "darwin", "SDL3 GUI test runs on macOS only")
class GuiTest(unittest.TestCase):
    @staticmethod
    def winid_for(name):
        if not WINID.exists():
            return None
        r = subprocess.run([str(WINID), name], capture_output=True, text=True)
        if r.returncode != 0 or not r.stdout.strip():
            return None
        return r.stdout.splitlines()[0].split()[0]

    def test_frames_smoke(self):
        with tempfile.TemporaryDirectory() as tmp:
            r = run("gui", "--frames", "3", "--out-dir", tmp, timeout=60)
            self.assertEqual(r.returncode, 0, r.stderr)

    def test_gui_exports_and_quit(self):
        skip_if_locked(self)
        if not WINID.exists():
            self.skipTest("requires the winid helper (Accessibility window lookup)")
        with tempfile.TemporaryDirectory() as tmp:
            scene = Path(tmp) / "studio.json"
            self.assertEqual(run("studio", scene).returncode, 0)
            proc = subprocess.Popen(
                [str(BIN), "gui", "--scene", str(scene), "--out-dir", tmp],
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            try:
                wid = None
                for _ in range(80):
                    time.sleep(0.25)
                    wid = self.winid_for("cblender")
                    if wid:
                        break
                self.assertIsNotNone(wid, "cblender window never appeared")
                time.sleep(0.8)
                script = ('tell application "System Events" to tell (first process whose unix id is '
                          f'{proc.pid}) to set frontmost to true')

                def activate():
                    subprocess.run(["osascript", "-e", script], capture_output=True, text=True)
                    time.sleep(0.35)

                def key(k, cmd=False):
                    activate()
                    if cmd:
                        subprocess.run(["osascript", "-e", f'tell application "System Events" to keystroke "{k}" using command down'],
                                       capture_output=True, text=True)
                    else:
                        subprocess.run(["osascript", "-e", f'tell application "System Events" to keystroke "{k}"'],
                                       capture_output=True, text=True)

                obj_path = Path(tmp) / "cblender-export.obj"
                key("o")
                for _ in range(40):
                    time.sleep(0.2)
                    if obj_path.exists() and obj_path.stat().st_size > 100:
                        break
                self.assertTrue(obj_path.exists(), "pressing O did not export cblender-export.obj")
                self.assertIn("o Cube", obj_path.read_text())

                # add a cube (A), enter edit mode (Tab), move it, then undo
                key("a")
                time.sleep(0.3)
                key("s", cmd=True)
                scene_out = Path(tmp) / "cblender-scene.json"
                for _ in range(40):
                    time.sleep(0.2)
                    if scene_out.exists():
                        break
                self.assertTrue(scene_out.exists(), "Cmd+S did not save cblender-scene.json")
                data = json.loads(scene_out.read_text())
                self.assertEqual(len(data["objects"]), 5, "the A key should add a Cube")

                png_path = Path(tmp) / "cblender-render.png"
                key("p")
                for _ in range(120):
                    time.sleep(0.25)
                    if png_path.exists() and png_path.stat().st_size > 500:
                        break
                self.assertTrue(png_path.exists(), "pressing P did not render cblender-render.png")
                w, h, px = read_png(png_path)
                self.assertEqual((w, h), (960, 720))
                self.assertIsNone(proc.poll(), "cblender exited unexpectedly")

                key("v")  # leave the render preview
                time.sleep(0.3)
                activate()
                subprocess.run(["osascript", "-e", 'tell application "System Events" to key code 53'],
                               capture_output=True, text=True)  # Esc
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    pass
            finally:
                if proc.poll() is None:
                    proc.terminate()
                    try:
                        proc.wait(timeout=5)
                    except subprocess.TimeoutExpired:
                        proc.kill()


if __name__ == "__main__":
    unittest.main()
