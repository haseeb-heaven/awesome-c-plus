#!/usr/bin/env python3
"""Render determinism regression tests for cplus-browser.

Every fixture in fixtures/pages must render to byte-identical PNGs across
separate process runs.  This guards the use-after-realloc class of bugs where
a box pointer held across an arena growth made inline/relative layout depend
on heap state (floats-position.html was the reported case).

Zero network.  Run: python3 -m pytest tests/cplus-browser/test_determinism.py
"""
import glob
import hashlib
import os
import subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")
PAGES = os.path.join(HERE, "fixtures", "pages")


def _ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def _render_digest(page, out_path):
    p = subprocess.run(
        [BIN, "render", page, "--width", "800", "--height", "600", "-o", out_path],
        capture_output=True, text=True)
    assert p.returncode == 0, f"{os.path.basename(page)}: {p.stderr}"
    with open(out_path, "rb") as fh:
        data = fh.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    return hashlib.sha256(data).hexdigest()


def _fixtures():
    return sorted(glob.glob(os.path.join(PAGES, "*.html")))


def test_all_fixtures_render_byte_identically_across_runs(tmp_path):
    _ensure_built()
    fixtures = _fixtures()
    assert len(fixtures) == 14, fixtures
    mismatches = {}
    for page in fixtures:
        digests = [
            _render_digest(page, str(tmp_path / f"{os.path.basename(page)[:-5]}-{i}.png"))
            for i in range(2)
        ]
        if len(set(digests)) != 1:
            mismatches[os.path.basename(page)] = digests
    assert not mismatches, f"nondeterministic renders: {mismatches}"


def test_floats_position_render_is_stable_across_many_runs(tmp_path):
    _ensure_built()
    page = os.path.join(PAGES, "floats-position.html")
    digests = [
        _render_digest(page, str(tmp_path / f"floats-position-{i}.png"))
        for i in range(8)
    ]
    assert len(set(digests)) == 1, digests
