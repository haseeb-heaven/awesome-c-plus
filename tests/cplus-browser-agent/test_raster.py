"""End-to-end tests for the W1-1 software rasterizer (cb_raster.hp).

Compiles the raster module (src/raster/*.cp + shims/cb_image_shim.c) into a
small test driver with the C+ 0.4.0-alpha compiler, runs the in-module
selftest, renders a test canvas, encodes it to PNG and JPEG, and verifies the
encoded bytes in Python with a pure-Python PNG decoder (no PIL required).
"""
from __future__ import annotations

import os
import shutil
import struct
import subprocess
import zlib
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser-agent"
SRC = APP / "src"
SHIM = APP / "shims" / "cb_image_shim.c"

RASTER_FILES = [
    "cb_raster_path.cp",
    "cb_raster_canvas.cp",
    "cb_raster_fill.cp",
    "cb_raster_stroke.cp",
    "cb_raster_image.cp",
    "cb_raster_encode.cp",
    "cb_raster_filter.cp",
    "cb_raster_selftest.cp",
]

DRIVER_SOURCE = r"""
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "src/include/cb_raster.hp"
#include "src/raster/cb_raster_internal.hp"

static const unsigned char CHECKER_PNG[] = { /*PNG_BYTES*/ };

static void write_all(const char *path, const char *data, size_t len) {
    FILE *f = fopen(path, "wb");
    size_t wrote;
    if (!f) return;
    wrote = fwrite(data, 1, len, f);
    (void)wrote;
    fclose(f);
}

int main(int argc, char **argv) {
    const char *outdir = argc > 1 ? argv[1] : ".";
    char path[1024];
    int failures;
    CbCanvas c;
    CbPath p;
    CbStrokeStyle st;
    CbBuf buf;
    CbRect r;

    failures = cb_raster_selftest();
    printf("selftest_failures=%d\n", failures);

    cb_canvas_init(&c, 64, 48);
    cb_canvas_clear(&c, cb_color_rgba8(16, 32, 48, 255));
    r = cb_rect_make(4.0f, 4.0f, 12.0f, 10.0f);
    cb_canvas_fill_rect(&c, &r, cb_color_rgba8(220, 30, 40, 255), CB_BLEND_NORMAL);
    cb_path_init(&p);
    cb_path_arc(&p, 30.0f, 24.0f, 10.0f, 10.0f, 0.0f, 6.2831853f);
    cb_path_close(&p);
    cb_canvas_fill_path_rule(&c, &p, cb_color_rgba8(30, 200, 80, 255), NULL, CB_BLEND_NORMAL, 0);
    cb_path_drop(&p);

    memset(&st, 0, sizeof(st));
    st.width = 3.0f;
    st.color = cb_color_rgba8(255, 255, 255, 255);
    st.cap = CB_CAP_ROUND;
    st.join = CB_JOIN_ROUND;
    st.miter_limit = 4.0f;
    cb_canvas_draw_line(&c, 8.0f, 38.0f, 56.0f, 38.0f, &st, CB_BLEND_NORMAL);

    cb_path_init(&p);
    r = cb_rect_make(40.0f, 0.0f, 20.0f, 20.0f);
    cb_path_rect(&p, &r);
    {
        CbRect clip = cb_rect_make(0.0f, 0.0f, 64.0f, 8.0f);
        cb_canvas_fill_path(&c, &p, cb_color_rgba8(50, 50, 250, 255), &clip, CB_BLEND_NORMAL);
    }
    cb_path_drop(&p);

    cb_buf_init(&buf);
    if (cb_image_encode_png(&c, &buf) == 0) {
        snprintf(path, sizeof(path), "%s/out.png", outdir);
        write_all(path, buf.data, buf.len);
        printf("png_bytes=%lu\n", (unsigned long)buf.len);
    }
    cb_buf_clear(&buf);
    if (cb_image_encode_jpeg(&c, 85, &buf) == 0) {
        snprintf(path, sizeof(path), "%s/out.jpg", outdir);
        write_all(path, buf.data, buf.len);
        printf("jpeg_bytes=%lu\n", (unsigned long)buf.len);
        {
            CbImage jimg;
            CPLUS_NULLABLE const char *err = NULL;
            int rc = cb_image_decode((const unsigned char *)buf.data, buf.len, &jimg, &err);
            printf("jpeg_decode_rc=%d %u %u\n", rc, jimg.width, jimg.height);
            if (rc == 0) cb_image_free(&jimg);
        }
    }
    cb_buf_drop(&buf);
    cb_canvas_drop(&c);

    {
        CbImage img;
        CPLUS_NULLABLE const char *err = NULL;
        int rc = cb_image_decode(CHECKER_PNG, sizeof(CHECKER_PNG), &img, &err);
        printf("input_decode_rc=%d %u %u\n", rc, img.width, img.height);
        if (rc == 0) {
            CbImage small;
            cb_image_resize(&img, 8u, 8u, &small);
            {
                CbCanvas c2;
                cb_canvas_init(&c2, 12, 12);
                cb_canvas_draw_image(&c2, &small, 2, 2, 1.0f, CB_BLEND_NORMAL);
                cb_buf_init(&buf);
                if (cb_image_encode_png(&c2, &buf) == 0) {
                    snprintf(path, sizeof(path), "%s/out_resized.png", outdir);
                    write_all(path, buf.data, buf.len);
                }
                cb_buf_drop(&buf);
                cb_canvas_drop(&c2);
            }
            cb_image_free(&small);
            cb_image_free(&img);
        }
    }
    return failures == 0 ? 0 : 1;
}
"""


def find_cplus() -> Path:
    env = os.environ.get("CPLUS")
    candidates = [Path(env)] if env else []
    candidates.append(Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+")
    found = shutil.which("c+")
    if found:
        candidates.append(Path(found))
    for c in candidates:
        if c and c.is_file():
            return c
    pytest.skip("C+ 0.4.0-alpha toolchain not found")


def find_stb_dir(cplus: Path) -> Path:
    for cand in [
        cplus.resolve().parent.parent / "third_party" / "stb",
        Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "third_party" / "stb",
    ]:
        if (cand / "stb_image.h").is_file():
            return cand
    pytest.skip("stb_image.h not found in the C+ SDK")


# ---------------------------------------------------------------------------
# Minimal pure-Python PNG reader/writer (8-bit RGBA, non-interlaced)
# ---------------------------------------------------------------------------


def png_write_rgba(path: Path, width: int, height: int, pixels: bytes) -> None:
    def chunk(tag: bytes, data: bytes) -> bytes:
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)

    raw = bytearray()
    stride = width * 4
    for y in range(height):
        raw.append(0)
        raw.extend(pixels[y * stride : (y + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    blob = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    path.write_bytes(blob)


def png_read_rgba(path: Path) -> tuple[int, int, bytes]:
    data = path.read_bytes()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "bad PNG signature"
    pos = 8
    width = height = bit_depth = color_type = interlace = 0
    idat = bytearray()
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos : pos + 4])
        tag = data[pos + 4 : pos + 8]
        body = data[pos + 8 : pos + 8 + length]
        (crc,) = struct.unpack(">I", data[pos + 8 + length : pos + 12 + length])
        assert crc == (zlib.crc32(tag + body) & 0xFFFFFFFF), f"bad CRC in {tag!r}"
        pos += 12 + length
        if tag == b"IHDR":
            width, height, bit_depth, color_type, _, _, interlace = struct.unpack(">IIBBBBB", body)
        elif tag == b"IDAT":
            idat.extend(body)
        elif tag == b"IEND":
            break
    assert bit_depth == 8 and color_type == 6 and interlace == 0, (bit_depth, color_type, interlace)
    raw = zlib.decompress(bytes(idat))
    stride = width * 4
    out = bytearray(height * stride)
    prev = bytearray(stride)
    offset = 0
    for y in range(height):
        flt = raw[offset]
        offset += 1
        line = bytearray(raw[offset : offset + stride])
        offset += stride
        for i in range(stride):
            a = line[i - 4] if i >= 4 else 0
            b = prev[i]
            c = prev[i - 4] if i >= 4 else 0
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
        out[y * stride : (y + 1) * stride] = line
        prev = line
    return width, height, bytes(out)


def pixel_at(rgba: bytes, width: int, x: int, y: int) -> tuple[int, int, int, int]:
    i = (y * width + x) * 4
    return rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]


def near(actual, expected, tol=2) -> bool:
    return all(abs(a - e) <= tol for a, e in zip(actual, expected))


# ---------------------------------------------------------------------------
# Build + run fixture
# ---------------------------------------------------------------------------


@pytest.fixture(scope="module")
def raster_driver(tmp_path_factory):
    cplus = find_cplus()
    stb_dir = find_stb_dir(cplus)
    work = tmp_path_factory.mktemp("raster_build")
    driver_cp = APP / f".raster_driver_{os.getpid()}.cp"
    binary = work / "raster_driver"
    shim_obj = work / "cb_image_shim.o"
    try:
        checker = bytes(
            [
                255, 0, 0, 255, 0, 255, 0, 255,
                0, 0, 255, 255, 255, 255, 255, 255,
            ]
        )
        checker_png = work / "checker.png"
        png_write_rgba(checker_png, 2, 2, checker)
        blob = checker_png.read_bytes()
        driver_text = DRIVER_SOURCE.replace(
            "/*PNG_BYTES*/", ", ".join(str(b) for b in blob)
        )
        driver_cp.write_text(driver_text)
        res = subprocess.run(
            ["clang", "-O2", "-c", str(SHIM), f"-I{stb_dir}", "-o", str(shim_obj)],
            capture_output=True,
            text=True,
        )
        assert res.returncode == 0, f"shim compile failed:\n{res.stderr}"
        sources = [str(driver_cp), str(SRC / "base" / "cb_base.cp")] + [
            str(SRC / "raster" / name) for name in RASTER_FILES
        ]
        cmd = (
            [str(cplus)]
            + sources
            + [
                "--release",
                "--default",
                "--no-werror",
                "--sanitize=none",
                "-I",
                str(APP),
                "-l",
                "m",
                "-o",
                str(binary),
                "--",
                str(shim_obj),
            ]
        )
        res = subprocess.run(cmd, cwd=str(APP), capture_output=True, text=True, timeout=600)
        assert res.returncode == 0 and binary.is_file(), f"raster build failed:\n{res.stdout}\n{res.stderr}"
        yield binary
    finally:
        if driver_cp.exists():
            driver_cp.unlink()


def test_raster_selftest_and_png_encode(raster_driver, tmp_path):
    outdir = tmp_path / "out"
    outdir.mkdir()
    res = subprocess.run(
        [str(raster_driver), str(outdir)], capture_output=True, text=True, timeout=120
    )
    assert res.returncode == 0, f"driver failed:\n{res.stdout}\n{res.stderr}"
    assert "selftest_failures=0" in res.stdout, res.stdout
    assert "0 failed" in res.stdout, res.stdout

    png_path = outdir / "out.png"
    assert png_path.is_file()
    width, height, rgba = png_read_rgba(png_path)
    assert (width, height) == (64, 48)
    assert near(pixel_at(rgba, width, 0, 0), (16, 32, 48, 255)), pixel_at(rgba, width, 0, 0)
    assert near(pixel_at(rgba, width, 8, 8), (220, 30, 40, 255)), pixel_at(rgba, width, 8, 8)
    assert near(pixel_at(rgba, width, 30, 24), (30, 200, 80, 255)), pixel_at(rgba, width, 30, 24)
    assert near(pixel_at(rgba, width, 32, 38), (255, 255, 255, 255), tol=3)
    assert near(pixel_at(rgba, width, 45, 4), (50, 50, 250, 255)), pixel_at(rgba, width, 45, 4)
    assert near(pixel_at(rgba, width, 45, 12), (16, 32, 48, 255)), pixel_at(rgba, width, 45, 12)
    # Circle edge pixel is anti-aliased (partially green).
    edge = pixel_at(rgba, width, 20, 24)
    assert edge[1] > 60 and edge[1] < 245, edge

    jpeg_path = outdir / "out.jpg"
    assert jpeg_path.is_file()
    jpeg = jpeg_path.read_bytes()
    assert jpeg[:2] == b"\xff\xd8" and jpeg[-2:] == b"\xff\xd9"
    assert len(jpeg) > 500
    assert "jpeg_decode_rc=0 64 48" in res.stdout, res.stdout
    # Locate SOF0 and check the dimensions encoded in the JPEG header.
    pos = 2
    dims = None
    while pos + 9 < len(jpeg):
        if jpeg[pos] != 0xFF:
            pos += 1
            continue
        marker = jpeg[pos + 1]
        if marker in (0xC0, 0xC2):
            h, w = struct.unpack(">HH", jpeg[pos + 5 : pos + 9])
            dims = (w, h)
            break
        if marker in (0xD8, 0xD9) or 0xD0 <= marker <= 0xD7:
            pos += 2
            continue
        (seglen,) = struct.unpack(">H", jpeg[pos + 2 : pos + 4])
        pos += 2 + seglen
    assert dims == (64, 48), dims

    resized_path = outdir / "out_resized.png"
    assert resized_path.is_file()
    rw, rh, rrgba = png_read_rgba(resized_path)
    assert (rw, rh) == (12, 12)
    assert "input_decode_rc=0 2 2" in res.stdout, res.stdout
    assert near(pixel_at(rrgba, rw, 2, 2), (255, 0, 0, 255), tol=2), pixel_at(rrgba, rw, 2, 2)
    assert near(pixel_at(rrgba, rw, 9, 9), (255, 255, 255, 255), tol=2), pixel_at(rrgba, rw, 9, 9)
    mid = pixel_at(rrgba, rw, 6, 6)
    assert mid[0] > 100 and mid[1] > 100 and mid[2] > 100, mid
