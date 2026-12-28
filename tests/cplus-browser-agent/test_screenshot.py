"""Pixel-level screenshot tests for the cplus-browser-agent CLI.

These guard the full layout -> paint -> raster -> PNG chain: a screenshot must
actually paint the page, not just emit a white PNG of the right size. Each
output is decoded with a pure-Python PNG reader (no PIL) and compared against
committed upstream goldens where applicable.
"""
from __future__ import annotations

import functools
import http.server
import os
import struct
import subprocess
import threading
import zlib
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser-agent"
SRC = APP / "src"
BIN = APP / "bin" / "cplus-browser-agent"
FIXTURES = HERE / "fixtures"
PAGES = FIXTURES / "pages"
GOLDEN = FIXTURES / "golden"
VIEWPORT = "640x500"


def _newest_source_mtime() -> float:
    newest = 0.0
    for path in SRC.rglob("*"):
        if path.is_file():
            newest = max(newest, path.stat().st_mtime)
    return max(newest, (APP / "build.sh").stat().st_mtime)


@pytest.fixture(scope="session")
def binary() -> Path:
    if (not BIN.is_file()) or (_newest_source_mtime() > BIN.stat().st_mtime):
        proc = subprocess.run(
            ["bash", str(APP / "build.sh")],
            cwd=str(APP),
            capture_output=True,
            text=True,
            timeout=900,
        )
        assert proc.returncode == 0, proc.stdout[-2000:] + proc.stderr[-2000:]
    assert BIN.is_file() and os.access(BIN, os.X_OK)
    return BIN


class _QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *args):  # noqa: D401 - silence request logging
        pass


@pytest.fixture(scope="session")
def base_url():
    handler = functools.partial(_QuietHandler, directory=str(FIXTURES))
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        yield f"http://127.0.0.1:{server.server_address[1]}"
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=5)


def _decode_png(data: bytes) -> tuple[int, int, list[tuple[int, int, int]]]:
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "bad PNG signature"
    pos = 8
    width = height = color_type = 0
    idat = bytearray()
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos : pos + 4])
        tag = data[pos + 4 : pos + 8]
        body = data[pos + 8 : pos + 8 + length]
        (crc,) = struct.unpack(">I", data[pos + 8 + length : pos + 12 + length])
        assert crc == (zlib.crc32(tag + body) & 0xFFFFFFFF), f"bad CRC in {tag!r}"
        pos += 12 + length
        if tag == b"IHDR":
            width, height, bit_depth, color_type, _, _, interlace = struct.unpack(
                ">IIBBBBB", body
            )
            assert bit_depth == 8 and interlace == 0
        elif tag == b"IDAT":
            idat.extend(body)
        elif tag == b"IEND":
            break
    assert color_type in (2, 6), color_type
    bpp = 4 if color_type == 6 else 3
    raw = zlib.decompress(bytes(idat))
    stride = width * bpp
    prev = bytearray(stride)
    pixels: list[tuple[int, int, int]] = []
    offset = 0
    for _y in range(height):
        flt = raw[offset]
        offset += 1
        line = bytearray(raw[offset : offset + stride])
        offset += stride
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if flt == 0:
                v = line[i]
            elif flt == 1:
                v = (line[i] + a) & 0xFF
            elif flt == 2:
                v = (line[i] + b) & 0xFF
            elif flt == 3:
                v = (line[i] + ((a + b) >> 1)) & 0xFF
            elif flt == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                pred = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                v = (line[i] + pred) & 0xFF
            else:
                raise AssertionError(f"unknown PNG filter {flt}")
            line[i] = v
        for x in range(0, stride, bpp):
            pixels.append((line[x], line[x + 1], line[x + 2]))
        prev = line
    return width, height, pixels


def _stats(pixels: list[tuple[int, int, int]]) -> dict[str, int]:
    white = 0
    dark = 0
    for r, g, b in pixels:
        if r == 255 and g == 255 and b == 255:
            white += 1
        if r < 64 and g < 64 and b < 64:
            dark += 1
    return {"total": len(pixels), "white": white, "nonwhite": len(pixels) - white, "dark": dark}


def run_shot(binary: Path, *args: str) -> bytes:
    proc = subprocess.run(
        [str(binary), "screenshot", *args], capture_output=True, timeout=60
    )
    assert proc.returncode == 0, proc.stderr.decode(errors="replace")[-500:]
    return proc.stdout


def test_screenshot_red_body_paints_background_and_text(binary: Path) -> None:
    out = run_shot(
        binary,
        "--html",
        '<html><body style="background-color:#c00"><h1>Hello</h1><p>world</p></body></html>',
        "--viewport",
        "320x240",
    )
    w, h, px = _decode_png(out)
    assert (w, h) == (320, 240)
    s = _stats(px)
    assert s["nonwhite"] > 5000, "red body background must be painted"
    assert s["dark"] > 20, "text ink must be painted"
    red = sum(1 for r, g, b in px if r > 150 and g < 80 and b < 80)
    assert red > 5000, f"expected red background pixels, got {red}"


def test_screenshot_text_page_paints_dark_ink(binary: Path) -> None:
    out = run_shot(
        binary,
        "--html",
        "<html><body><p>Hello painted text</p></body></html>",
        "--viewport",
        "320x120",
    )
    w, h, px = _decode_png(out)
    assert (w, h) == (320, 120)
    s = _stats(px)
    assert s["dark"] > 20, f"expected dark glyph pixels, got {s}"
    assert s["nonwhite"] > 20, f"expected non-white pixels, got {s}"


@pytest.mark.parametrize("page", sorted(p.name for p in PAGES.glob("*.html")))
def test_screenshot_fixture_matches_golden_shape(binary: Path, base_url: str, page: str) -> None:
    proc = subprocess.run(
        [
            str(binary),
            "screenshot",
            "--viewport",
            VIEWPORT,
            f"{base_url}/pages/{page}",
        ],
        capture_output=True,
        timeout=60,
    )
    assert proc.returncode == 0, proc.stderr.decode(errors="replace")[-500:]
    w, h, px = _decode_png(proc.stdout)
    gw, gh, gpx = _decode_png((GOLDEN / page.rsplit(".", 1)[0] / "shot.png").read_bytes())
    assert (w, h) == (gw, gh), f"{page}: dimensions differ from golden"
    ours = _stats(px)
    golden = _stats(gpx)
    assert ours["nonwhite"] > 0, f"{page}: screenshot is all white"
    assert ours["nonwhite"] >= golden["nonwhite"] * 0.1, (
        f"{page}: painted area far below golden ({ours['nonwhite']} vs {golden['nonwhite']})"
    )
    if golden["dark"] > 50:
        assert ours["dark"] > 0, f"{page}: golden has text ink but screenshot has none"
