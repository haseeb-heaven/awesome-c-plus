#!/usr/bin/env python3
"""Paint module tests (Wave 1 W1-7) for cplus-browser.

Compiles the paint sources together with the test-only harness at
apps/cplus-browser/src/paint/tests/paint_harness.cp (which supplies a
contract-conforming canvas plus stub fonts/images/SVG), renders small
synthetic scenes and checks the pixels.

Run: python3 -m pytest tests/cplus-browser/test_paint.py
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
SRC = os.path.join(APP, "src")
PAINT = os.path.join(SRC, "paint")
BIN = os.path.join(APP, "bin", "paint_harness")

SOURCES = [
    os.path.join(SRC, "base", "fc_base.cp"),
    os.path.join(PAINT, "fc_paint_util.cp"),
    os.path.join(PAINT, "fc_paint_text.cp"),
    os.path.join(PAINT, "fc_paint_image.cp"),
    os.path.join(PAINT, "fc_paint_svg.cp"),
    os.path.join(PAINT, "fc_paint_form.cp"),
    os.path.join(PAINT, "fc_paint.cp"),
    os.path.join(PAINT, "fc_paint_selftest.cp"),
    os.path.join(PAINT, "tests", "paint_harness.cp"),
]


def _compiler():
    cand = os.path.join(os.path.expanduser("~"), ".capy", "work", "cplus-sdk-0.4.0", "bin", "c+")
    if os.path.isfile(cand) and os.access(cand, os.X_OK):
        return cand
    return "c+"


def _needs_build():
    if not os.path.isfile(BIN):
        return True
    bin_m = os.path.getmtime(BIN)
    for s in SOURCES:
        if os.path.getmtime(s) > bin_m:
            return True
    inc = os.path.join(SRC, "include")
    for f in os.listdir(inc):
        if f.endswith(".hp") and os.path.getmtime(os.path.join(inc, f)) > bin_m:
            return True
    for f in os.listdir(PAINT):
        if f.endswith(".hp") and os.path.getmtime(os.path.join(PAINT, f)) > bin_m:
            return True
    return False


def ensure_harness():
    os.makedirs(os.path.dirname(BIN), exist_ok=True)
    if not _needs_build():
        return BIN
    cmd = [_compiler(), "--debug", "--no-werror", "--sanitize=none",
           "-I", os.path.join(SRC, "include")] + SOURCES + ["-lm", "-o", BIN]
    p = subprocess.run(cmd, capture_output=True, text=True)
    if p.returncode != 0:
        sys.stderr.write(p.stdout)
        sys.stderr.write(p.stderr)
        raise AssertionError("paint harness build failed")
    return BIN


def run_scene(scene):
    bin_path = ensure_harness()
    fd, path = tempfile.mkstemp(suffix=".raw")
    os.close(fd)
    try:
        p = subprocess.run([bin_path, scene, path], capture_output=True, text=True)
        assert p.returncode == 0, p.stderr
        with open(path, "rb") as fh:
            data = fh.read()
    finally:
        if os.path.exists(path):
            os.remove(path)
    nl = data.index(b"\n")
    w, h = [int(v) for v in data[:nl].decode().split()]
    px = data[nl + 1:]
    assert len(px) == w * h * 4, (len(px), w, h)
    return w, h, px


def pixel(px, w, x, y):
    i = (y * w + x) * 4
    return px[i], px[i + 1], px[i + 2], px[i + 3]


def is_white(p):
    return p[0] >= 250 and p[1] >= 250 and p[2] >= 250


def test_selftest_passes():
    bin_path = ensure_harness()
    p = subprocess.run([bin_path, "selftest"], capture_output=True, text=True)
    assert p.returncode == 0, p.stderr
    assert "fc_paint: border top-left blue" in p.stderr
    assert "FAIL" not in p.stderr


def test_background_box():
    w, h, px = run_scene("background")
    assert (w, h) == (64, 32)
    assert pixel(px, w, 16, 16) == (0x33, 0x66, 0xCC, 255)
    assert is_white(pixel(px, w, 4, 4))
    assert is_white(pixel(px, w, 40, 10))


def test_border_radius():
    w, h, px = run_scene("rounded")
    assert is_white(pixel(px, w, 0, 0))
    assert pixel(px, w, 16, 16) == (255, 0, 0, 255)
    assert pixel(px, w, 1, 16)[0] == 255


def test_borders_solid_and_dashed():
    w, h, px = run_scene("border")
    assert pixel(px, w, 10, 5) == (0, 160, 0, 255)
    assert is_white(pixel(px, w, 20, 13))
    assert pixel(px, w, 5, 15) == (0, 160, 0, 255)
    assert pixel(px, w, 5, 26) == (255, 0, 0, 255)
    assert is_white(pixel(px, w, 12, 26))
    assert pixel(px, w, 17, 26) == (255, 0, 0, 255)


def test_gradients():
    w, h, px = run_scene("gradient")
    left = pixel(px, w, 1, 5)
    right = pixel(px, w, 38, 5)
    mid = pixel(px, w, 20, 5)
    assert left[0] < 30 and left[1] < 30
    assert right[0] > 225 and right[1] > 225
    assert 90 <= mid[0] <= 170 and abs(mid[0] - mid[1]) <= 2
    ctr = pixel(px, w, 20, 21)
    edge = pixel(px, w, 1, 15)
    assert ctr[0] > 200 and ctr[2] < 60
    assert edge[2] > 200 and edge[0] < 60


def test_box_shadow():
    w, h, px = run_scene("shadow")
    assert pixel(px, w, 15, 12) == (0, 0, 255, 255)
    assert is_white(pixel(px, w, 60, 2))
    shadow = pixel(px, w, 32, 20)
    assert not is_white(shadow) and shadow[0] == shadow[1] == shadow[2]


def test_text_run_and_underline():
    w, h, px = run_scene("text")
    dark = 0
    for y in range(0, 22):
        for x in range(4, 14):
            p = pixel(px, w, x, y)
            if p[0] < 80 and p[1] < 80 and p[2] < 80:
                dark += 1
    assert dark > 10
    underline = pixel(px, w, 13, 19)
    assert underline[0] < 80 and underline[1] < 80
    assert is_white(pixel(px, w, 40, 4))


def test_image_replaced_box_nearest_scale():
    w, h, px = run_scene("image")
    assert pixel(px, w, 5, 5) == (255, 0, 0, 255)
    assert pixel(px, w, 17, 5) == (0, 255, 0, 255)
    assert pixel(px, w, 5, 17) == (0, 0, 255, 255)
    assert pixel(px, w, 17, 17) == (255, 255, 0, 255)
    assert is_white(pixel(px, w, 1, 1))


def test_inline_svg_document():
    w, h, px = run_scene("svg")
    assert pixel(px, w, 10, 8) == (0, 255, 255, 255)
    assert is_white(pixel(px, w, 30, 8))


def test_stacking_order():
    w, h, px = run_scene("stacking")
    assert pixel(px, w, 6, 6) == (255, 0, 0, 255)
    assert pixel(px, w, 12, 12) == (0, 0, 255, 255)
    assert pixel(px, w, 26, 26) == (0, 0, 255, 255)


def test_overflow_clip():
    w, h, px = run_scene("clip")
    assert pixel(px, w, 18, 18) == (0, 0, 255, 255)
    assert is_white(pixel(px, w, 28, 28))
    bg = pixel(px, w, 5, 20)
    assert bg[0] >= 235 and bg[1] >= 235 and bg[2] >= 235


def test_flat_paint_order_overrides_tree_order():
    w, h, px = run_scene("order")
    assert pixel(px, w, 12, 12) == (255, 0, 0, 255)
    assert pixel(px, w, 26, 26) == (0, 0, 255, 255)


def test_form_control_defaults():
    w, h, px = run_scene("form")
    border = pixel(px, w, 20, 4)
    assert 150 <= border[0] <= 190 and border[0] == border[1] == border[2]
    inner = pixel(px, w, 20, 12)
    assert inner[0] >= 240 and inner[1] >= 240 and inner[2] >= 240
    text_hits = 0
    for y in range(6, 18):
        for x in range(6, 40):
            p = pixel(px, w, x, y)
            if p[0] < 200 and abs(p[0] - p[1]) < 5:
                text_hits += 1
    assert text_hits > 5


def test_render_is_deterministic():
    a = run_scene("background")
    b = run_scene("background")
    assert a == b
