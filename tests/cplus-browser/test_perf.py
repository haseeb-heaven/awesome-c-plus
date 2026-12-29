#!/usr/bin/env python3
"""Performance regression guards for cplus-browser.

The style cascade is indexed by rightmost tag/id/class, so rendering a page
with many nodes and many CSS rules stays fast.  These budgets are deliberately
generous (several times the observed runtime) so they fail on algorithmic
regressions rather than machine load.

Run: python3 -m pytest tests/cplus-browser/test_perf.py
"""
import hashlib
import os
import subprocess
import time

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cplus-browser")
BIN = os.path.join(APP, "bin", "cplus-browser")
REALWORLD = os.path.join(HERE, "fixtures", "realworld")


def _ensure_built():
    if os.path.isfile(BIN) and os.access(BIN, os.X_OK):
        return
    subprocess.run(["bash", os.path.join(APP, "build.sh"), "--release"], check=True)


def _render(src, out, width, height, timeout):
    t0 = time.perf_counter()
    p = subprocess.run(
        [BIN, "render", src, "--width", str(width), "--height", str(height), "-o", out],
        capture_output=True, text=True, timeout=timeout,
    )
    elapsed = time.perf_counter() - t0
    if "not wired yet" in p.stderr:
        pytest.skip("renderer stub build")
    assert p.returncode == 0, p.stderr
    return elapsed


def test_many_nodes_many_rules_stays_fast(tmp_path):
    _ensure_built()
    n_nodes = 2000
    n_rules = 2000
    css = "\n".join(
        f".item.k{i} {{ color: #{i % 256:02x}{(i * 7) % 256:02x}{(i * 13) % 256:02x}; }}"
        for i in range(n_rules)
    )
    spans = "".join(f'<span class="item k{i % n_rules}">t{i % 10}</span>' for i in range(n_nodes))
    html = tmp_path / "big.html"
    html.write_text(
        "<!doctype html><html><head><meta name=\"viewport\" content=\"width=device-width\">"
        f"<style>{css}</style></head><body><div>{spans}</div></body></html>",
        encoding="utf-8",
    )
    out = tmp_path / "big.png"
    elapsed = _render(str(html), str(out), 800, 600, timeout=30)
    assert out.stat().st_size > 1000
    assert elapsed < 6.0, f"style/layout regression: {elapsed:.2f}s for {n_nodes} nodes x {n_rules} rules"


def test_saved_realworld_page_fast_and_deterministic(tmp_path):
    _ensure_built()
    src = os.path.join(REALWORLD, "hn.html")
    out1 = tmp_path / "hn1.png"
    out2 = tmp_path / "hn2.png"
    elapsed = _render(src, str(out1), 1200, 900, timeout=20)
    assert elapsed < 4.0, f"saved HN page render took {elapsed:.2f}s"
    _render(src, str(out2), 1200, 900, timeout=20)
    h1 = hashlib.sha256(out1.read_bytes()).hexdigest()
    h2 = hashlib.sha256(out2.read_bytes()).hexdigest()
    assert h1 == h2, "render output is not deterministic"
