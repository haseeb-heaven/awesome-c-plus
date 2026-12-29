"""End-to-end tests for the cplus-browser Wave 1 fonts module (W1-5).

Builds a small C+ harness from src/fonts/*.cp and shims/fc_fonts_shim.c, then
exercises the frozen fc_fonts.hp contract:

  * system font enumeration (CoreText on macOS, directory scan elsewhere)
  * loading TTF/OTF/TTC files and family/weight/italic resolution + fallback
  * font metrics (ascent, descent, line gap, x-height, cap height, upem)
  * cmap lookups (format 4 and non-BMP format 12), missing glyphs
  * glyf outlines rasterized to anti-aliased coverage bitmaps + glyph cache
  * UTF-8 shaping into glyph ids and pixel advances, kerning, text measurement

Zero network access.
"""
from __future__ import annotations

import hashlib
import os
import platform
import shutil
import subprocess
import tempfile
from pathlib import Path

import pytest

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
APP = ROOT / "apps" / "cplus-browser"
SRC = APP / "src"
FONTS_DIR = SRC / "fonts"
SHIM = APP / "shims" / "fc_fonts_shim.c"

HARNESS_TEMPLATE = r'''/* fc_font_test_harness.cp — generated test driver for the fonts module. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "@@INCLUDE_DIR@@/fc_base.hp"
#include "@@INCLUDE_DIR@@/fc_fonts.hp"
#include "@@INCLUDE_DIR@@/../fonts/fc_font_internal.hp"
#include "@@INCLUDE_DIR@@/../fonts/fc_fonts_fallback.hp"

int main(int argc, char **argv) {
    fc_font_db db;
    int rc = 0;
    int argi = 1;
    uint32_t i;
    if (argc < 2) {
        fprintf(stderr, "usage: harness [--add PATH]... COMMAND ...\n");
        return 2;
    }
    if (fc_fonts_init(&db) != 0) {
        fprintf(stderr, "db init failed\n");
        return 1;
    }
    while (argi < argc) {
        if (strcmp(argv[argi], "--add") == 0 && argi + 1 < argc) {
            if (fc_fonts_load_file(&db, argv[argi + 1]) == FC_NONE_ID) rc = 1;
            argi += 2;
        } else if (strcmp(argv[argi], "--scan") == 0) {
            if (fc_fonts_resolve(&db, "sans-serif", 400, 0) == FC_NONE_ID) rc = 1;
            argi++;
        } else {
            break;
        }
    }
    argv = argv + (argi - 1);
    argc = argc - (argi - 1);
    if (argc < 2) {
        fprintf(stderr, "missing command\n");
        fc_fonts_drop(&db);
        return 2;
    }
    if (strcmp(argv[1], "scan") == 0) {
        fc_font_id id = fc_fonts_resolve(&db, "sans-serif", 400, 0);
        printf("%u %u\n", (unsigned)id, (unsigned)db.face_count);
    } else if (strcmp(argv[1], "add") == 0 && argc >= 3) {
        fc_font_id first = fc_fonts_load_file(&db, argv[2]);
        fc_font_id again = fc_fonts_load_file(&db, argv[2]);
        printf("%u %u %u\n", (unsigned)first, (unsigned)again, (unsigned)db.face_count);
    } else if (strcmp(argv[1], "list") == 0) {
        fc_font_face *faces = (fc_font_face *)db.faces;
        for (i = 0; i < db.face_count; i++) {
            fc_font_face *f = &faces[i];
            printf("%u|%s|%s|%u|%d|%d|%u|%u|%u|%d|%d|%s\n", (unsigned)(i + 1),
                   f->family ? f->family : "", f->style ? f->style : "", f->weight, f->italic,
                   f->monospace, f->upem, f->num_glyphs, f->cmap_fmt, f->loca_long,
                   f->kern.length > 0 ? 1 : 0, f->path ? f->path : "");
        }
    } else if (strcmp(argv[1], "resolve") == 0 && argc >= 5) {
        fc_font_id id = fc_fonts_resolve(&db, argv[2], (uint32_t)strtoul(argv[3], NULL, 10),
                                         atoi(argv[4]));
        fc_font_face *f = NULL;
        if (id != FC_NONE_ID && id > 0 && id <= db.face_count)
            f = ((fc_font_face *)db.faces) + (id - 1);
        if (f != NULL && f->family != NULL) printf("%u %s\n", (unsigned)id, f->family);
        else printf("%u \n", (unsigned)id);
    } else if (strcmp(argv[1], "metrics") == 0 && argc >= 3) {
        fc_font_metrics m;
        if (fc_fonts_metrics(&db, (fc_font_id)strtoul(argv[2], NULL, 10), &m) != 0) {
            printf("ERR\n");
            rc = 1;
        } else {
            printf("%.3f %.3f %.3f %.3f %.3f %.3f\n", m.ascent, m.descent, m.line_gap,
                   m.x_height, m.cap_height, m.units_per_em);
        }
    } else if (strcmp(argv[1], "glyph_for") == 0 && argc >= 4) {
        fc_font_id fid = (fc_font_id)strtoul(argv[2], NULL, 10);
        fc_font_face *f = NULL;
        if (fid != FC_NONE_ID && fid > 0 && fid <= db.face_count)
            f = ((fc_font_face *)db.faces) + (fid - 1);
        if (!f || fc_font_face_ensure(f) != 0) printf("0\n");
        else printf("%u\n", (unsigned)fc_font_face_glyph(f, (uint32_t)strtoul(argv[3], NULL, 10)));
    } else if (strcmp(argv[1], "measure") == 0 && argc >= 5) {
        printf("%.4f\n", fc_fonts_measure(&db, (fc_font_id)strtoul(argv[2], NULL, 10),
                                          (float)atof(argv[3]), argv[4], (uint32_t)strlen(argv[4])));
    } else if (strcmp(argv[1], "shape") == 0 && argc >= 5) {
        fc_glyph_id glyphs[256];
        float adv[256];
        uint32_t count = 0, k;
        if (fc_fonts_shape(&db, (fc_font_id)strtoul(argv[2], NULL, 10), (float)atof(argv[3]),
                           argv[4], (uint32_t)strlen(argv[4]), glyphs, adv, 256, &count) != 0) {
            printf("ERR\n");
            rc = 1;
        } else {
            printf("count %u\n", count);
            for (k = 0; k < count; k++) printf("%u %.4f\n", (unsigned)glyphs[k], adv[k]);
        }
    } else if (strcmp(argv[1], "shape_cap") == 0 && argc >= 6) {
        fc_glyph_id glyphs[256];
        float adv[256];
        uint32_t count = 0;
        uint32_t cap = (uint32_t)strtoul(argv[5], NULL, 10);
        if (fc_fonts_shape(&db, (fc_font_id)strtoul(argv[2], NULL, 10), (float)atof(argv[3]),
                           argv[4], (uint32_t)strlen(argv[4]), glyphs, adv, cap, &count) != 0) {
            printf("ERR\n");
            rc = 1;
        } else {
            printf("count %u\n", count);
        }
    } else if (strcmp(argv[1], "glyph") == 0 && argc >= 5) {
        fc_glyph_bitmap bmp;
        if (fc_fonts_glyph(&db, (fc_font_id)strtoul(argv[2], NULL, 10),
                           (fc_glyph_id)strtoul(argv[3], NULL, 10), (float)atof(argv[4]),
                           &bmp) != 0) {
            printf("ERR\n");
            rc = 1;
        } else {
            uint32_t x, y;
            unsigned long long sum = 0;
            unsigned maxv = 0, ink = 0;
            for (y = 0; y < bmp.h; y++) {
                for (x = 0; x < bmp.w; x++) {
                    unsigned char a = bmp.alpha[y * bmp.w + x];
                    sum += a;
                    if (a > maxv) maxv = a;
                    if (a > 0) ink++;
                }
            }
            printf("w %u h %u left %d top %d advance %.4f ink %u max %u sum %llu\n", bmp.w,
                   bmp.h, bmp.left, bmp.top, bmp.advance, ink, maxv, sum);
            printf("cache %u\n", db.cache_count);
            for (y = 0; y < bmp.h; y++) {
                for (x = 0; x < bmp.w; x++) {
                    unsigned char a = bmp.alpha[y * bmp.w + x];
                    putchar(a >= 128 ? '#' : (a > 0 ? '+' : '.'));
                }
                putchar('\n');
            }
            fc_fonts_bitmap_drop(&bmp);
        }
    } else if (strcmp(argv[1], "glyph_twice") == 0 && argc >= 5) {
        fc_glyph_bitmap a, b;
        if (fc_fonts_glyph(&db, (fc_font_id)strtoul(argv[2], NULL, 10),
                           (fc_glyph_id)strtoul(argv[3], NULL, 10), (float)atof(argv[4]),
                           &a) != 0 ||
            fc_fonts_glyph(&db, (fc_font_id)strtoul(argv[2], NULL, 10),
                           (fc_glyph_id)strtoul(argv[3], NULL, 10), (float)atof(argv[4]),
                           &b) != 0) {
            printf("ERR\n");
            rc = 1;
        } else {
            int same = a.w == b.w && a.h == b.h &&
                       (a.w * a.h == 0 ||
                        memcmp(a.alpha, b.alpha, (size_t)a.w * (size_t)a.h) == 0);
            printf("cache %u same %d\n", db.cache_count, same);
            fc_fonts_bitmap_drop(&a);
            fc_fonts_bitmap_drop(&b);
        }
    } else if (strcmp(argv[1], "raw") == 0 && argc >= 5) {
        printf("%.4f\n", fc_fonts_measure(&db, (fc_font_id)strtoul(argv[2], NULL, 10),
                                          (float)atof(argv[3]), argv[4],
                                          (uint32_t)strtoul(argv[4], NULL, 10)));
    } else if (strcmp(argv[1], "span") == 0 && argc >= 5) {
        fc_glyph_span spans[64];
        uint32_t count = 0, k;
        if (fc_fonts_shape_span(&db, (fc_font_id)strtoul(argv[2], NULL, 10),
                                (float)atof(argv[3]), argv[4],
                                (uint32_t)strlen(argv[4]), spans, 64, &count) != 0) {
            printf("ERR\n");
            rc = 1;
        } else {
            printf("count %u\n", count);
            for (k = 0; k < count; k++)
                printf("%u %u %.4f %u\n", (unsigned)spans[k].font, (unsigned)spans[k].glyph,
                       spans[k].advance, (unsigned)spans[k].codepoint);
        }
    } else {
        fprintf(stderr, "unknown command\n");
        rc = 2;
    }
    fc_fonts_drop(&db);
    return rc;
}
'''


def _find_cplus() -> str:
    env = os.environ.get("CPLUS")
    if env and Path(env).is_file():
        return env
    sdk = Path.home() / ".capy" / "work" / "cplus-sdk-0.4.0" / "bin" / "c+"
    if sdk.is_file():
        return str(sdk)
    found = shutil.which("c+")
    assert found, "C+ compiler 0.4.0-alpha not found (set CPLUS)"
    return found


def _build_key() -> str:
    h = hashlib.sha256(HARNESS_TEMPLATE.encode())
    for p in sorted(FONTS_DIR.glob("*")):
        if p.is_file():
            h.update(p.name.encode())
            h.update(p.read_bytes())
    h.update(SHIM.read_bytes())
    return h.hexdigest()[:16]


@pytest.fixture(scope="session")
def harness() -> Path:
    cache = Path(tempfile.gettempdir()) / "cplus-browser-font-tests"
    cache.mkdir(parents=True, exist_ok=True)
    key = _build_key()
    binp = cache / f"font_harness_{key}"
    if binp.is_file() and os.access(binp, os.X_OK):
        return binp
    work = cache / f"build_{key}"
    work.mkdir(parents=True, exist_ok=True)
    harness_src = work / "fc_font_test_harness.cp"
    harness_src.write_text(HARNESS_TEMPLATE.replace("@@INCLUDE_DIR@@", str(SRC / "include")))
    cc = shutil.which("clang") or shutil.which("cc") or "cc"
    shim_obj = work / "fc_fonts_shim.o"
    proc = subprocess.run([cc, "-c", "-O2", str(SHIM), "-o", str(shim_obj)],
                          capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr[-2000:]
    sources = [
        str(harness_src),
        *[str(p) for p in sorted(FONTS_DIR.glob("*.cp"))],
        str(shim_obj),
    ]
    cmd = [
        _find_cplus(), *sources,
        "--release", "--default", "--no-werror", "--sanitize=none",
        "-I", str(SRC / "include"), "-I", str(SRC), "-l", "m", "-o", str(binp),
    ]
    if platform.system() == "Darwin":
        cmd += ["--", "-framework", "CoreText", "-framework", "CoreFoundation"]
    proc = subprocess.run(cmd, capture_output=True, text=True)
    assert proc.returncode == 0, (proc.stdout[-1500:] + proc.stderr[-2500:])
    assert binp.is_file()
    return binp


def run(harness: Path, *args, check: bool = True) -> str:
    proc = subprocess.run([str(harness), *[str(a) for a in args]],
                          capture_output=True, text=True)
    if check:
        assert proc.returncode == 0, f"{args}: rc={proc.returncode} {proc.stderr[-1000:]}"
    return proc.stdout


def _first_existing(paths: list[str]) -> str | None:
    for p in paths:
        if Path(p).is_file():
            return p
    return None


LATIN_FONT = _first_existing([
    "/System/Library/Fonts/Supplemental/Arial.ttf",
    "/System/Library/Fonts/Supplemental/Andale Mono.ttf",
    "/System/Library/Fonts/SFNS.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
    "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    "/usr/share/fonts/truetype/noto/NotoSans-Regular.ttf",
    "/usr/share/fonts/dejavu/DejaVuSans.ttf",
])

TTC_FONT = _first_existing([
    "/System/Library/Fonts/Helvetica.ttc",
    "/System/Library/Fonts/Supplemental/Arial Bold.ttf",
    "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttc",
])


def parse_face_line(line: str) -> dict:
    parts = line.split("|")
    return {
        "id": int(parts[0]),
        "family": parts[1],
        "style": parts[2],
        "weight": int(parts[3]),
        "italic": int(parts[4]),
        "monospace": int(parts[5]),
        "upem": int(parts[6]),
        "num_glyphs": int(parts[7]),
        "cmap_fmt": int(parts[8]),
        "loca_long": int(parts[9]),
        "kern": int(parts[10]),
        "path": parts[11],
    }


def list_faces(harness: Path, *prefix) -> list[dict]:
    out = run(harness, *prefix, "list")
    return [parse_face_line(l) for l in out.splitlines() if l.strip()]


def pick_latin_face(harness: Path) -> dict:
    assert LATIN_FONT, "no Latin system font found for tests"
    faces = list_faces(harness, "--add", LATIN_FONT)
    assert faces, f"no faces parsed from {LATIN_FONT}"
    for f in faces:
        if f["num_glyphs"] > 100 and f["cmap_fmt"] in (4, 12):
            return f
    return faces[0]


def parse_glyph(out: str) -> dict:
    lines = out.splitlines()
    head = lines[0].split()
    info = {
        "w": int(head[1]),
        "h": int(head[3]),
        "left": int(head[5]),
        "top": int(head[7]),
        "advance": float(head[9]),
        "ink": int(head[11]),
        "max": int(head[13]),
        "sum": int(head[15]),
        "cache": int(lines[1].split()[1]),
        "rows": lines[2:],
    }
    return info


# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------

def test_module_sources_exist():
    for name in ("fc_font_sfnt.cp", "fc_font_cmap.cp", "fc_font_glyf.cp",
                 "fc_font_raster.cp", "fc_font_metrics.cp", "fc_font_shape.cp",
                 "fc_fonts_db.cp"):
        assert (FONTS_DIR / name).is_file(), f"missing src/fonts/{name}"
    assert (FONTS_DIR / "fc_font_internal.hp").is_file()
    assert SHIM.is_file(), "missing shims/fc_fonts_shim.c"
    text = SHIM.read_text()
    assert "fc_sysfonts_enumerate" in text
    assert "CTFontManagerCopyAvailablePostScriptNames" in text
    assert "fc_font_rasterize_path" in (FONTS_DIR / "fc_font_raster.cp").read_text()
    header = (SRC / "include" / "fc_fonts.hp").read_text()
    for sym in ("fc_fonts_init", "fc_fonts_drop", "fc_fonts_load_file", "fc_fonts_resolve",
                "fc_fonts_metrics", "fc_fonts_measure", "fc_fonts_glyph",
                "fc_fonts_bitmap_drop", "fc_fonts_shape"):
        assert sym in header


def test_add_file_and_list(harness):
    assert LATIN_FONT, "no Latin system font found"
    out = run(harness, "add", LATIN_FONT).split()
    assert int(out[0]) > 0 and int(out[0]) != 0xFFFFFFFF
    assert int(out[0]) == int(out[1]), "re-adding the same file should return the same id"
    faces = list_faces(harness, "--add", LATIN_FONT)
    assert len(faces) == int(out[2])
    face = pick_latin_face(harness)
    assert face["family"]
    assert 16 <= face["upem"] <= 16384
    assert face["num_glyphs"] > 100
    assert face["cmap_fmt"] in (4, 12)
    assert 100 <= face["weight"] <= 900


def test_scan_system_and_resolve(harness):
    out = run(harness, "scan").split()
    fid, face_count = int(out[0]), int(out[1])
    assert fid > 0 and fid != 0xFFFFFFFF, "resolve(sans-serif) should find a face"
    assert face_count >= 10, "expected the system font scan to find faces"
    faces = list_faces(harness, "--scan")
    families = {f["family"].lower() for f in faces}
    assert any(k in fam for fam in families
               for k in ("helvetica", "arial", "dejavu", "liberation", "noto"))

    def resolve(family, weight=400, italic=0):
        line = run(harness, "resolve", family, weight, italic).strip()
        parts = line.split(" ", 1)
        return int(parts[0]), parts[1] if len(parts) > 1 else ""

    fid, fam = resolve("sans-serif")
    assert fid > 0 and fid != 0xFFFFFFFF and fam
    fid, fam = resolve("monospace")
    assert fid > 0 and fid != 0xFFFFFFFF
    assert any(k in fam.lower() for k in ("mono", "courier", "menlo", "consol"))
    fid, fam = resolve("serif")
    assert fid > 0 and fid != 0xFFFFFFFF
    fid, fam = resolve("sans-serif", 700, 1)
    assert fid > 0 and fid != 0xFFFFFFFF and fam
    fid, fam = resolve("Definitely Not An Installed Font 12345")
    assert fid > 0 and fid != 0xFFFFFFFF and fam
    if any(f["family"].lower() == "helvetica" for f in faces):
        fid, fam = resolve("Helvetica")
        assert fid > 0 and fam.lower() == "helvetica"


def test_metrics(harness):
    face = pick_latin_face(harness)
    out = run(harness, "--add", LATIN_FONT, "metrics", face["id"]).split()
    assert len(out) == 6
    ascent, descent, line_gap, x_height, cap_height, upem = map(float, out)
    assert upem == float(face["upem"])
    assert 0.5 * upem < ascent < 1.3 * upem, ascent
    assert 0.0 < descent < 0.5 * upem, descent
    assert 0.3 * upem <= x_height <= cap_height <= ascent, (x_height, cap_height)
    assert line_gap >= 0.0 or abs(line_gap) < 0.2 * upem
    bad = run(harness, "--add", LATIN_FONT, "metrics", 9999, check=False)
    assert "ERR" in bad


def test_cmap_lookup_and_missing(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    for cp in (65, 97, 48, 32, 126, 169):
        gid = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, cp).strip())
        assert gid > 0, f"U+{cp:04X} should map to a glyph"
    assert int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 0x10FFFF).strip()) == 0
    assert int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 0x4E2D).strip()) == 0
    assert int(run(harness, "--add", LATIN_FONT, "glyph_for", 9999, 65).strip()) == 0


def test_cmap_format12_non_bmp(harness):
    apple_symbols = "/System/Library/Fonts/Apple Symbols.ttf"
    if not Path(apple_symbols).is_file():
        pytest.skip("no format-12 system font on this host")
    faces = list_faces(harness, "--add", apple_symbols)
    assert faces
    fmt12 = [f for f in faces if f["cmap_fmt"] == 12]
    if not fmt12:
        pytest.skip("host font has no format-12 cmap")
    fid = fmt12[0]["id"]
    gid = int(run(harness, "--add", apple_symbols, "glyph_for", fid, 0x1D11E).strip())
    assert gid > 0, "format 12 cmap should map U+1D11E (musical G clef)"


def test_glyph_bitmap_for_A_and_O(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    gid_a = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 65).strip())
    gid_o = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 79).strip())
    assert gid_a > 0 and gid_o > 0
    size = 64.0
    a = parse_glyph(run(harness, "--add", LATIN_FONT, "glyph", fid, gid_a, size))
    assert a["w"] > 8 and a["h"] > 16
    assert a["ink"] > 0 and a["max"] >= 200
    assert a["advance"] > 30.0
    assert a["left"] <= 0 or a["left"] < a["advance"]
    assert a["top"] < 0, "capital A's top row is above the baseline"
    assert any("#" in r for r in a["rows"])
    # 'A' has a solid bottom band and a pointed top: bottom row wider than top band
    bottom_ink = a["rows"][-2].count("#")
    top_ink = a["rows"][0].count("#")
    assert bottom_ink > top_ink
    o = parse_glyph(run(harness, "--add", LATIN_FONT, "glyph", fid, gid_o, size))
    assert o["ink"] > 0
    # 'O' has a counter: the middle row is inked at the sides and empty in the centre.
    mid = o["rows"][o["h"] // 2]
    assert "#" in mid or "+" in mid
    assert mid[o["w"] // 2] == ".", f"centre of O should be empty, row: {mid!r}"


def test_glyph_bitmap_scales_with_size(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    gid = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 65).strip())
    small = parse_glyph(run(harness, "--add", LATIN_FONT, "glyph", fid, gid, 24.0))
    large = parse_glyph(run(harness, "--add", LATIN_FONT, "glyph", fid, gid, 96.0))
    assert large["h"] > small["h"] * 2
    assert large["w"] > small["w"] * 2
    assert abs(large["advance"] - small["advance"] * 4.0) < 0.5
    assert large["ink"] > small["ink"]


def test_space_glyph_has_no_ink(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    gid = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 32).strip())
    assert gid > 0
    sp = parse_glyph(run(harness, "--add", LATIN_FONT, "glyph", fid, gid, 32.0))
    assert sp["ink"] == 0
    assert sp["advance"] > 0.0
    assert sp["h"] == 1


def test_composite_glyph_has_two_parts(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    gid_e = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 69).strip())
    gid_acc = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 201).strip())
    if gid_e == 0 or gid_acc == 0:
        pytest.skip("font lacks E / É")
    e = parse_glyph(run(harness, "--add", LATIN_FONT, "glyph", fid, gid_e, 64.0))
    acc = parse_glyph(run(harness, "--add", LATIN_FONT, "glyph", fid, gid_acc, 64.0))
    assert acc["ink"] > e["ink"], "the acute accent should add ink above E"
    assert acc["top"] < e["top"], "the acute accent extends above E"


def test_glyph_cache(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    gid = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 72).strip())
    out = run(harness, "--add", LATIN_FONT, "glyph_twice", fid, gid, 40.0).split()
    assert out[0] == "cache" and int(out[1]) == 1
    assert out[2] == "same" and out[3] == "1"


def test_shape_advances_and_width(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    out = run(harness, "--add", LATIN_FONT, "shape", fid, 16.0, "Hello").strip().splitlines()
    assert out[0] == "count 5"
    rows = [l.split() for l in out[1:]]
    assert len(rows) == 5
    width = sum(float(r[1]) for r in rows)
    for r in rows:
        assert int(r[0]) > 0
        assert float(r[1]) > 0.0
    measured = float(run(harness, "--add", LATIN_FONT, "measure", fid, 16.0, "Hello").strip())
    assert abs(measured - width) < 0.02
    dbl = float(run(harness, "--add", LATIN_FONT, "measure", fid, 32.0, "Hello").strip())
    assert abs(dbl - measured * 2.0) < 0.05
    cap = run(harness, "--add", LATIN_FONT, "shape_cap", fid, 16.0, "Hello", 2)
    assert cap.strip() == "count 2"
    assert float(run(harness, "--add", LATIN_FONT, "measure", fid, 16.0, "").strip()) == 0.0
    bad = run(harness, "--add", LATIN_FONT, "shape", 9999, 16.0, "Hi", check=False)
    assert "ERR" in bad


def test_shape_utf8_multibyte(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    out = run(harness, "--add", LATIN_FONT, "shape", fid, 16.0, "AéB").strip().splitlines()
    assert out[0] == "count 3"
    rows = [l.split() for l in out[1:]]
    assert all(int(r[0]) > 0 for r in rows)
    w = float(run(harness, "--add", LATIN_FONT, "measure", fid, 16.0, "AéB").strip())
    assert abs(w - sum(float(r[1]) for r in rows)) < 0.02
    # missing glyph maps to .notdef (0) but still advances
    out2 = run(harness, "--add", LATIN_FONT, "shape", fid, 16.0, "中").strip().splitlines()
    assert out2[0] == "count 1"
    assert out2[1].split()[0] == "0"
    # malformed UTF-8 must not loop or crash
    proc = subprocess.run([str(harness), "--add", LATIN_FONT, "measure", str(fid), "16", b"\xff"],
                          capture_output=True)
    assert proc.returncode == 0
    assert float(proc.stdout.decode().strip()) >= 0.0


def test_shape_kerning_pair(harness):
    faces = list_faces(harness, "--add", LATIN_FONT)
    kern_faces = [f for f in faces if f["kern"] == 1]
    if not kern_faces:
        pytest.skip("this font has no legacy kern table")
    fid = kern_faces[0]["id"]
    w_a = float(run(harness, "--add", LATIN_FONT, "measure", fid, 32.0, "A").strip())
    w_v = float(run(harness, "--add", LATIN_FONT, "measure", fid, 32.0, "V").strip())
    w_av = float(run(harness, "--add", LATIN_FONT, "measure", fid, 32.0, "AV").strip())
    assert w_av <= w_a + w_v + 1e-3


def test_ttc_collection_faces(harness):
    if not TTC_FONT or not TTC_FONT.endswith(".ttc"):
        pytest.skip("no .ttc font on this host")
    faces = list_faces(harness, "--add", TTC_FONT)
    assert len(faces) >= 2, f"expected multiple faces in {TTC_FONT}"
    assert all(f["upem"] >= 16 for f in faces)
    assert all(f["num_glyphs"] > 0 for f in faces)


def test_bad_files_rejected(harness, tmp_path):
    proc = subprocess.run([str(harness), "--add", "/nonexistent/font.ttf", "list"],
                          capture_output=True, text=True)
    assert proc.returncode != 0
    assert proc.stdout.strip() == ""
    garbage = tmp_path / "garbage.ttf"
    garbage.write_bytes(b"not a font at all")
    proc = subprocess.run([str(harness), "--add", str(garbage), "list"],
                          capture_output=True, text=True)
    assert proc.returncode != 0
    assert proc.stdout.strip() == ""
    if LATIN_FONT:
        truncated = tmp_path / "truncated.ttf"
        truncated.write_bytes(Path(LATIN_FONT).read_bytes()[:120])
        proc = subprocess.run([str(harness), "--add", str(truncated), "list"],
                              capture_output=True, text=True)
        assert proc.returncode != 0
        assert proc.stdout.strip() == ""


def test_fallback_spans_cjk_symbol_and_cache(harness):
    """Missing glyphs resolve from a fallback face with that face's metrics."""
    scan = run(harness, "scan").split()
    primary = int(scan[0])
    assert primary > 0 and primary != 0xFFFFFFFF

    def spans(text):
        out = run(harness, "--scan", "span", primary, 16.0, text).strip().splitlines()
        assert out[0].startswith("count ")
        return [l.split() for l in out[1:]]

    rows = spans("A中❤")
    assert len(rows) == 3
    a_font, a_gid = int(rows[0][0]), int(rows[0][1])
    zh_font, zh_gid = int(rows[1][0]), int(rows[1][1])
    sym_font, sym_gid = int(rows[2][0]), int(rows[2][1])
    assert a_font == primary and a_gid > 0 and float(rows[0][2]) > 0.0
    if zh_font == primary:
        pytest.skip("this host has no CJK-capable outline fallback font")
    assert int(rows[1][3]) == 0x4E2D
    assert zh_gid > 0 and zh_font != primary and float(rows[1][2]) > 0.0
    assert int(rows[2][3]) == 0x2764
    assert sym_gid > 0 and sym_font != primary and float(rows[2][2]) > 0.0
    # cached lookup is stable across calls
    assert spans("A中❤") == rows
    # fallback face metrics come from the fallback face itself
    m = run(harness, "--scan", "metrics", zh_font).strip().split()
    assert len(m) == 6 and float(m[5]) >= 16.0
    # measure includes the fallback glyph advance, not .notdef's
    w_a = float(run(harness, "--scan", "measure", primary, 16.0, "A").strip())
    w_az = float(run(harness, "--scan", "measure", primary, 16.0, "A中").strip())
    assert w_az - w_a > 1.0
