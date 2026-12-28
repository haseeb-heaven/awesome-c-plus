"""End-to-end tests for the cplus-browser-agent Wave 1 fonts module (W1-5).

Builds a small C+ harness from src/base/cb_base.cp, src/fonts/*.cp and
shims/cb_sysfonts_shim.c (with a minimal CbPath implementation so the test
does not need the raster stream), then exercises:

  * system font enumeration (CoreText on macOS, directory scan elsewhere)
  * registering TTF/TTC files, family matching and fallbacks
  * head/hhea/hmtx/maxp/OS/2/post metrics
  * cmap format 4 and 12 lookup, missing glyphs
  * glyf simple and composite outlines, flattened to a bitmap and checked
  * shape/advance widths, kerning and missing-glyph fallback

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
APP = ROOT / "apps" / "cplus-browser-agent"
SRC = APP / "src"
FONTS_DIR = SRC / "fonts"
SHIM = APP / "shims" / "cb_sysfonts_shim.c"

HARNESS_TEMPLATE = r'''/* cb_font_test_harness.cp — generated test driver for the fonts module. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#include "@@INCLUDE_DIR@@/cb_base.hp"
#include "@@INCLUDE_DIR@@/cb_raster.hp"
#include "@@INCLUDE_DIR@@/cb_fonts.hp"
#include "@@INCLUDE_DIR@@/../fonts/cb_font_internal.hp"

/* ---- minimal CbPath implementation (normally owned by W1-1 raster) ---- */
void cb_path_init(CbPath *path) { if (path) memset(path, 0, sizeof(*path)); }
void cb_path_drop(CbPath *path) {
    if (!path) return;
    if (path->verbs) free(path->verbs);
    if (path->points) free(path->points);
    memset(path, 0, sizeof(*path));
}
void cb_path_clear(CbPath *path) {
    if (!path) return;
    path->verb_count = 0;
    path->point_count = 0;
}
static int cb_path_verb(CbPath *path, uint8_t verb, int npts) {
    if (path->verb_count == path->verb_capacity) {
        uint32_t cap = path->verb_capacity ? path->verb_capacity * 2 : 16;
        uint8_t *next = (uint8_t *)realloc(path->verbs, cap);
        if (!next) return -1;
        path->verbs = next;
        path->verb_capacity = cap;
    }
    if (npts > 0) {
        uint32_t need = path->point_count + (uint32_t)npts;
        if (need > path->point_capacity) {
            uint32_t cap = path->point_capacity ? path->point_capacity * 2 : 32;
            CbPoint *next;
            while (cap < need) cap *= 2;
            next = (CbPoint *)realloc(path->points, (size_t)cap * sizeof(CbPoint));
            if (!next) return -1;
            path->points = next;
            path->point_capacity = cap;
        }
    }
    path->verbs[path->verb_count++] = verb;
    return 0;
}
int cb_path_move_to(CbPath *path, float x, float y) {
    if (!path) return -1;
    if (cb_path_verb(path, CB_PATH_MOVE, 1) != 0) return -1;
    path->points[path->point_count].x = x;
    path->points[path->point_count].y = y;
    path->point_count++;
    return 0;
}
int cb_path_line_to(CbPath *path, float x, float y) {
    if (!path) return -1;
    if (cb_path_verb(path, CB_PATH_LINE, 1) != 0) return -1;
    path->points[path->point_count].x = x;
    path->points[path->point_count].y = y;
    path->point_count++;
    return 0;
}
int cb_path_quad_to(CbPath *path, float cx, float cy, float x, float y) {
    if (!path) return -1;
    if (cb_path_verb(path, CB_PATH_QUAD, 2) != 0) return -1;
    path->points[path->point_count].x = cx;
    path->points[path->point_count].y = cy;
    path->points[path->point_count + 1].x = x;
    path->points[path->point_count + 1].y = y;
    path->point_count += 2;
    return 0;
}
int cb_path_cubic_to(CbPath *path, float c1x, float c1y, float c2x, float c2y, float x, float y) {
    if (!path) return -1;
    if (cb_path_verb(path, CB_PATH_CUBIC, 3) != 0) return -1;
    path->points[path->point_count].x = c1x;
    path->points[path->point_count].y = c1y;
    path->points[path->point_count + 1].x = c2x;
    path->points[path->point_count + 1].y = c2y;
    path->points[path->point_count + 2].x = x;
    path->points[path->point_count + 2].y = y;
    path->point_count += 3;
    return 0;
}
int cb_path_close(CbPath *path) {
    if (!path) return -1;
    return cb_path_verb(path, CB_PATH_CLOSE, 0);
}

static void print_path(const CbPath *p) {
    uint32_t i, pi = 0;
    for (i = 0; i < p->verb_count; i++) {
        uint8_t v = p->verbs[i];
        if (v == CB_PATH_MOVE) {
            printf("M %.3f %.3f\n", p->points[pi].x, p->points[pi].y); pi += 1;
        } else if (v == CB_PATH_LINE) {
            printf("L %.3f %.3f\n", p->points[pi].x, p->points[pi].y); pi += 1;
        } else if (v == CB_PATH_QUAD) {
            printf("Q %.3f %.3f %.3f %.3f\n", p->points[pi].x, p->points[pi].y,
                   p->points[pi + 1].x, p->points[pi + 1].y);
            pi += 2;
        } else if (v == CB_PATH_CUBIC) {
            printf("C %.3f %.3f %.3f %.3f %.3f %.3f\n", p->points[pi].x, p->points[pi].y,
                   p->points[pi + 1].x, p->points[pi + 1].y, p->points[pi + 2].x,
                   p->points[pi + 2].y);
            pi += 3;
        } else if (v == CB_PATH_CLOSE) {
            printf("Z\n");
        }
    }
}

int main(int argc, char **argv) {
    CbFontDb db;
    int rc = 0;
    int argi = 1;
    size_t i;
    if (argc < 2) {
        fprintf(stderr, "usage: harness [--scan|--add PATH]... COMMAND ...\n");
        return 2;
    }
    if (cb_font_db_init(&db) != 0) {
        fprintf(stderr, "db init failed\n");
        return 1;
    }
    while (argi < argc) {
        if (strcmp(argv[argi], "--scan") == 0) {
            if (cb_font_db_scan_system(&db) < 0) rc = 1;
            argi++;
        } else if (strcmp(argv[argi], "--add") == 0 && argi + 1 < argc) {
            if (cb_font_db_add_file(&db, argv[argi + 1]) < 0) rc = 1;
            argi += 2;
        } else {
            break;
        }
    }
    argv = argv + (argi - 1);
    argc = argc - (argi - 1);
    if (argc < 2) {
        fprintf(stderr, "missing command\n");
        cb_font_db_drop(&db);
        return 2;
    }
    if (strcmp(argv[1], "scan") == 0) {
        int n = cb_font_db_scan_system(&db);
        printf("%d\n", n);
    } else if (strcmp(argv[1], "add") == 0 && argc >= 3) {
        int n = cb_font_db_add_file(&db, argv[2]);
        int again = cb_font_db_add_file(&db, argv[2]);
        printf("%d %d\n", n, again);
    } else if (strcmp(argv[1], "list") == 0) {
        for (i = 0; i < db.face_count; i++) {
            CbFontFace *f = &db.faces[i];
            printf("%u|%s|%s|%u|%d|%d|%u|%u|%u|%d|%d|%s\n", (unsigned)(i + 1),
                   f->family ? f->family : "", f->style ? f->style : "", f->weight, f->italic,
                   f->monospace, f->upem, f->num_glyphs, f->cmap_fmt, f->loca_long,
                   f->kern.length > 0 ? 1 : 0, f->path ? f->path : "");
        }
    } else if (strcmp(argv[1], "glyph_for") == 0 && argc >= 4) {
        printf("%u\n", (unsigned)cb_font_glyph_for(&db, (CbFontId)strtoul(argv[2], NULL, 10),
                                                   (uint32_t)strtoul(argv[3], NULL, 10)));
    } else if (strcmp(argv[1], "match") == 0 && argc >= 6) {
        CbFontDesc desc;
        const char *fam = "";
        CbFontId id;
        desc.family = argv[2];
        desc.size_px = 16.0f;
        desc.weight = atoi(argv[3]);
        desc.style = (CbFontStyle)atoi(argv[4]);
        desc.monospace = atoi(argv[5]);
        id = cb_font_match(&db, &desc, &fam);
        printf("%u %s\n", (unsigned)id, fam ? fam : "(null)");
    } else if (strcmp(argv[1], "metrics") == 0 && argc >= 4) {
        CbFontMetrics m;
        CbFontId id = (CbFontId)strtoul(argv[2], NULL, 10);
        float size = (float)atof(argv[3]);
        if (cb_font_metrics(&db, id, size, &m) != 0) {
            printf("ERR\n");
            rc = 1;
        } else {
            printf("%.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f %.4f\n", m.ascent, m.descent,
                   m.line_gap, m.x_height, m.cap_height, m.underline_position,
                   m.underline_thickness, m.strikeout_position, m.strikeout_thickness,
                   m.ascent + m.descent + m.line_gap);
        }
    } else if (strcmp(argv[1], "glyph_metrics") == 0 && argc >= 5) {
        CbGlyphMetrics gm;
        CbFontId id = (CbFontId)strtoul(argv[2], NULL, 10);
        uint32_t gid = (uint32_t)strtoul(argv[3], NULL, 10);
        float size = (float)atof(argv[4]);
        if (cb_font_glyph_metrics(&db, id, gid, size, &gm) != 0) {
            printf("ERR\n");
            rc = 1;
        } else {
            printf("%u %.4f %.4f %.4f %.4f %.4f %.4f\n", (unsigned)gm.glyph_id, gm.advance, gm.lsb,
                   gm.x0, gm.y0, gm.x1, gm.y1);
        }
    } else if (strcmp(argv[1], "glyph_advance") == 0 && argc >= 5) {
        printf("%.4f\n", cb_font_glyph_advance(&db, (CbFontId)strtoul(argv[2], NULL, 10),
                                                (uint32_t)strtoul(argv[3], NULL, 10),
                                                (float)atof(argv[4])));
    } else if (strcmp(argv[1], "glyph_path") == 0 && argc >= 5) {
        CbPath path;
        int r;
        cb_path_init(&path);
        r = cb_font_glyph_path(&db, (CbFontId)strtoul(argv[2], NULL, 10),
                               (uint32_t)strtoul(argv[3], NULL, 10), (float)atof(argv[4]), &path);
        if (r != 0) printf("NONE\n");
        else print_path(&path);
        cb_path_drop(&path);
    } else if (strcmp(argv[1], "shape") == 0 && argc >= 5) {
        CbGlyphRun run;
        CbFontId id = (CbFontId)strtoul(argv[2], NULL, 10);
        float size = (float)atof(argv[3]);
        uint32_t k;
        if (cb_font_shape(&db, id, argv[4], strlen(argv[4]), size, &run) != 0) {
            printf("ERR\n");
            rc = 1;
        } else {
            printf("count %u width %.4f font %u size %.2f\n", run.count, run.width,
                   (unsigned)run.font, run.size_px);
            for (k = 0; k < run.count; k++) {
                printf("%u %.4f %.4f %.4f %u\n", run.glyphs[k].glyph_id, run.glyphs[k].x,
                       run.glyphs[k].y, run.glyphs[k].advance, run.glyphs[k].cluster);
            }
            cb_glyph_run_drop(&run);
        }
    } else if (strcmp(argv[1], "text_width") == 0 && argc >= 5) {
        printf("%.4f\n", cb_font_text_width(&db, (CbFontId)strtoul(argv[2], NULL, 10), argv[4],
                                            strlen(argv[4]), (float)atof(argv[3])));
    } else if (strcmp(argv[1], "raw") == 0 && argc >= 5) {
        printf("%.4f\n", cb_font_text_width(&db, (CbFontId)strtoul(argv[2], NULL, 10), argv[4],
                                            (size_t)strtoul(argv[3], NULL, 10), 100.0f));
    } else {
        fprintf(stderr, "unknown command\n");
        rc = 2;
    }
    cb_font_db_drop(&db);
    return rc;
}
'''


# ---------------------------------------------------------------------------
# Build helpers
# ---------------------------------------------------------------------------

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
    cache = Path(tempfile.gettempdir()) / "cplus-browser-agent-font-tests"
    cache.mkdir(parents=True, exist_ok=True)
    key = _build_key()
    binp = cache / f"font_harness_{key}"
    if binp.is_file() and os.access(binp, os.X_OK):
        return binp
    work = cache / f"build_{key}"
    work.mkdir(parents=True, exist_ok=True)
    harness_src = work / "cb_font_test_harness.cp"
    harness_src.write_text(HARNESS_TEMPLATE.replace("@@INCLUDE_DIR@@", str(SRC / "include")))
    cc = shutil.which("clang") or shutil.which("cc") or "cc"
    shim_obj = work / "cb_sysfonts_shim.o"
    proc = subprocess.run([cc, "-c", "-O2", str(SHIM), "-o", str(shim_obj)],
                          capture_output=True, text=True)
    assert proc.returncode == 0, proc.stderr[-2000:]
    sources = [
        str(harness_src),
        str(SRC / "base" / "cb_base.cp"),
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


def glyph_path(harness: Path, font: str, face_id: int, gid: int, size: float) -> list:
    out = run(harness, "--add", font, "glyph_path", face_id, gid, size)
    if out.strip() == "NONE":
        return []
    cmds, cur = [], None
    for line in out.strip().splitlines():
        p = line.split()
        if p[0] == "M":
            cur = (float(p[1]), float(p[2]))
            cmds.append(("M", cur))
        elif p[0] == "L":
            cur = (float(p[1]), float(p[2]))
            cmds.append(("L", cur))
        elif p[0] == "Q":
            c = (float(p[1]), float(p[2]))
            e = (float(p[3]), float(p[4]))
            cmds.append(("Q", cur, c, e))
            cur = e
        elif p[0] == "Z":
            cmds.append(("Z",))
    return cmds


def flatten_path(cmds: list, steps: int = 12) -> list[list[tuple[float, float]]]:
    polys, cur_poly, cur = [], [], None
    for cmd in cmds:
        if cmd[0] == "M":
            if len(cur_poly) > 2:
                polys.append(cur_poly)
            cur = cmd[1]
            cur_poly = [cur]
        elif cmd[0] == "L":
            cur = cmd[1]
            cur_poly.append(cur)
        elif cmd[0] == "Q":
            p0, c, p1 = cur, cmd[1], cmd[2]
            for i in range(1, steps + 1):
                t = i / steps
                mt = 1.0 - t
                cur_poly.append((
                    mt * mt * p0[0] + 2 * mt * t * c[0] + t * t * p1[0],
                    mt * mt * p0[1] + 2 * mt * t * c[1] + t * t * p1[1],
                ))
            cur = p1
        elif cmd[0] == "Z":
            if len(cur_poly) > 2:
                polys.append(cur_poly)
            cur_poly = []
    if len(cur_poly) > 2:
        polys.append(cur_poly)
    return polys


def rasterize(polys: list, x0: float, y0: float, x1: float, y1: float, scale: float = 1.0):
    w = max(1, int((x1 - x0) * scale) + 1)
    h = max(2, int((y1 - y0) * scale) + 1)
    img = [[0] * w for _ in range(h)]
    edges = []
    for poly in polys:
        for a, b in zip(poly, poly[1:] + poly[:1]):
            if a[1] != b[1]:
                edges.append((a, b))
    for py in range(h):
        y = y0 + (py + 0.5) / scale
        xs = []
        for a, b in edges:
            if (a[1] <= y < b[1]) or (b[1] <= y < a[1]):
                t = (y - a[1]) / (b[1] - a[1])
                xs.append(a[0] + t * (b[0] - a[0]))
        xs.sort()
        for k in range(0, len(xs) - 1, 2):
            xa, xb = xs[k], xs[k + 1]
            for px in range(w):
                x = x0 + (px + 0.5) / scale
                if xa <= x < xb:
                    img[py][px] = 1
    return img


# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------

def test_module_sources_exist():
    assert (SRC / "include" / "cb_fonts.hp").is_file()
    for name in ("cb_font_sfnt.cp", "cb_font_cmap.cp", "cb_font_glyf.cp",
                 "cb_font_metrics.cp", "cb_font_db.cp", "cb_font_shape.cp"):
        assert (FONTS_DIR / name).is_file(), f"missing src/fonts/{name}"
    assert (FONTS_DIR / "cb_font_internal.hp").is_file()
    assert SHIM.is_file(), "missing shims/cb_sysfonts_shim.c"
    text = SHIM.read_text()
    assert "cb_sysfonts_enumerate" in text
    assert "CTFontManagerCopyAvailablePostScriptNames" in text


def test_add_file_and_list(harness):
    assert LATIN_FONT, "no Latin system font found"
    out = run(harness, "add", LATIN_FONT).split()
    assert int(out[0]) >= 1
    assert int(out[1]) == 0, "adding the same file twice should add no new faces"
    faces = list_faces(harness, "--add", LATIN_FONT)
    assert len(faces) == int(out[0])
    face = pick_latin_face(harness)
    assert face["family"]
    assert 16 <= face["upem"] <= 16384
    assert face["num_glyphs"] > 100
    assert face["cmap_fmt"] in (4, 12)
    assert 100 <= face["weight"] <= 900


def test_scan_system_and_match(harness):
    faces = list_faces(harness, "--scan")
    assert len(faces) >= 10, "expected the system font scan to find faces"
    families = {f["family"].lower() for f in faces}
    assert any(k in fam for fam in families for k in ("helvetica", "arial", "dejavu", "liberation", "noto"))

    def match(family, weight=400, style=0, mono=0):
        out = run(harness, "--scan", "match", family, weight, style, mono).strip()
        parts = out.split(" ", 1)
        return int(parts[0]), parts[1] if len(parts) > 1 else ""

    fid, fam = match("sans-serif")
    assert fid > 0 and fam
    fid, fam = match("monospace")
    assert fid > 0
    assert any(k in fam.lower() for k in ("mono", "courier", "menlo", "consol"))
    fid, fam = match("serif")
    assert fid > 0
    fid, fam = match("sans-serif", weight=700, style=1)
    assert fid > 0 and fam
    # unknown family falls back to an available font
    fid, fam = match("Definitely Not An Installed Font 12345")
    assert fid > 0 and fam
    # a known family picks that family
    if any(f["family"].lower() == "helvetica" for f in faces):
        fid, fam = match("Helvetica")
        assert fid > 0 and fam.lower() == "helvetica"


def test_metrics(harness):
    face = pick_latin_face(harness)
    out = run(harness, "--add", LATIN_FONT, "metrics", face["id"], 100).split()
    assert len(out) == 10
    ascent, descent, line_gap, x_height, cap_height, ul_pos, ul_thick, so_pos, so_thick, line_h = map(float, out)
    assert 40.0 < ascent < 130.0, ascent
    assert 0.0 < descent < ascent, descent
    assert line_gap >= 0.0 or line_gap < ascent
    assert abs(line_h - (ascent + descent + line_gap)) < 1e-3
    assert 30.0 <= x_height <= cap_height <= 95.0, (x_height, cap_height)
    assert ul_thick > 0.0 and so_thick > 0.0
    assert ul_pos >= 0.0  # y-down, below the baseline
    # metrics scale linearly with size
    out50 = run(harness, "--add", LATIN_FONT, "metrics", face["id"], 50).split()
    for a, b in zip(out[:5], out50[:5]):
        assert abs(float(a) * 0.5 - float(b)) < 0.02
    # invalid face id
    bad = run(harness, "--add", LATIN_FONT, "metrics", 9999, 100, check=False)
    assert "ERR" in bad


def test_cmap_lookup_and_missing(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    for cp in (65, 97, 48, 32, 126, 169):  # A a 0 space ~ ©
        gid = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, cp).strip())
        assert gid > 0, f"U+{cp:04X} should map to a glyph"
    assert int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 0x10FFFF).strip()) == 0
    assert int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 0x4E2D).strip()) == 0
    # out-of-range face id returns 0
    assert int(run(harness, "--add", LATIN_FONT, "glyph_for", 9999, 65).strip()) == 0


def test_cmap_format12_non_bmp(harness):
    apple_symbols = "/System/Library/Fonts/Apple Symbols.ttf"
    if not Path(apple_symbols).is_file():
        pytest.skip("no format-12 system font on this host")
    faces = list_faces(harness, "--add", apple_symbols)
    assert faces and faces[0]["cmap_fmt"] == 12, faces[:1]
    gid = int(run(harness, "--add", apple_symbols, "glyph_for", 1, 0x1D11E).strip())
    assert gid > 0, "format 12 cmap should map U+1D11E (musical G clef)"


def test_glyph_outline_bitmap(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    size = 64.0
    gid_a = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 65).strip())
    assert gid_a > 0
    cmds = glyph_path(harness, LATIN_FONT, fid, gid_a, size)
    assert cmds, "glyph A should have an outline"
    kinds = {c[0] for c in cmds}
    assert "M" in kinds and "Z" in kinds
    assert kinds & {"L", "Q"}
    gm = run(harness, "--add", LATIN_FONT, "glyph_metrics", fid, gid_a, size).split()
    x0, y0, x1, y1 = map(float, gm[3:7])
    assert x1 > x0 and y1 > y0
    polys = flatten_path(cmds)
    assert len(polys) >= 1
    xs = [p[0] for poly in polys for p in poly]
    ys = [p[1] for poly in polys for p in poly]
    assert min(xs) >= x0 - 0.1 and max(xs) <= x1 + 0.1
    assert min(ys) >= y0 - 0.1 and max(ys) <= y1 + 0.1
    bx0, by0, bx1, by1 = min(xs) - 1.0, min(ys) - 1.0, max(xs) + 1.0, max(ys) + 1.0
    img = rasterize(polys, bx0, by0, bx1, by1, 1.0)
    h, w = len(img), len(img[0])
    ink = sum(sum(row) for row in img)
    assert ink > 0
    coverage = ink / (w * h)
    assert 0.08 < coverage < 0.75, f"unexpected coverage {coverage:.3f}"
    band = max(1, int(h * 0.15))
    assert any(any(r) for r in img[:band]), "ink should reach the top band"
    assert any(any(r) for r in img[-band:]), "ink should reach the bottom band"
    mid_row = img[h // 2]
    assert any(mid_row)
    # 'O' has a counter: the bbox centre must be empty while the ring has ink
    gid_o = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 79).strip())
    ocmds = glyph_path(harness, LATIN_FONT, fid, gid_o, size)
    opolys = flatten_path(ocmds)
    ox = [p[0] for poly in opolys for p in poly]
    oy = [p[1] for poly in opolys for p in poly]
    oimg = rasterize(opolys, min(ox) - 1.0, min(oy) - 1.0, max(ox) + 1.0, max(oy) + 1.0, 1.0)
    oh, ow = len(oimg), len(oimg[0])
    assert sum(sum(r) for r in oimg) > 0
    assert oimg[oh // 2][ow // 2] == 0, "the centre of O should be a hole"
    assert any(oimg[oh // 2]) and any(oimg[oh // 4])


def test_space_has_no_outline(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    gid = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 32).strip())
    assert gid > 0
    assert glyph_path(harness, LATIN_FONT, fid, gid, 64) == []
    gm = run(harness, "--add", LATIN_FONT, "glyph_metrics", fid, gid, 64).split()
    advance = float(gm[1])
    assert advance > 0
    assert float(gm[3]) == 0.0 and float(gm[4]) == 0.0 and float(gm[5]) == 0.0 and float(gm[6]) == 0.0


def test_composite_glyph(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    gid_e = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 69).strip())   # E
    gid_acc = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 201).strip())  # É
    assert gid_e > 0 and gid_acc > 0
    e_cmds = glyph_path(harness, LATIN_FONT, fid, gid_e, 64)
    acc_cmds = glyph_path(harness, LATIN_FONT, fid, gid_acc, 64)
    assert len([c for c in acc_cmds if c[0] == "Z"]) >= 2, "É should have at least two contours"
    e_met = run(harness, "--add", LATIN_FONT, "glyph_metrics", fid, gid_e, 64).split()
    a_met = run(harness, "--add", LATIN_FONT, "glyph_metrics", fid, gid_acc, 64).split()
    assert float(a_met[4]) < float(e_met[4]), "the acute accent should extend above E"
    assert len([c for c in e_cmds if c[0] == "Z"]) >= 1


def test_glyph_metrics_and_advance_agree(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    gid = int(run(harness, "--add", LATIN_FONT, "glyph_for", fid, 65).strip())
    size = 48.0
    gm = run(harness, "--add", LATIN_FONT, "glyph_metrics", fid, gid, size).split()
    adv = float(run(harness, "--add", LATIN_FONT, "glyph_advance", fid, gid, size).strip())
    assert int(gm[0]) == gid
    assert abs(float(gm[1]) - adv) < 0.02
    assert adv > 0
    # advances scale linearly with size
    adv2 = float(run(harness, "--add", LATIN_FONT, "glyph_advance", fid, gid, size * 2).strip())
    assert abs(adv2 - adv * 2) < 0.05
    assert float(gm[5]) > float(gm[3]) and float(gm[6]) > float(gm[4])


def test_shape_widths_and_clusters(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    out = run(harness, "--add", LATIN_FONT, "shape", fid, 16, "Hello").strip().splitlines()
    first = out[0].split()
    assert first[0] == "count" and int(first[1]) == 5
    width = float(first[3])
    rows = [l.split() for l in out[1:]]
    assert len(rows) == 5
    clusters = [int(r[4]) for r in rows]
    assert clusters == [0, 1, 2, 3, 4]
    x = 0.0
    for r in rows:
        gx, gadv = float(r[1]), float(r[3])
        assert abs(gx - x) < 0.01
        assert gadv > 0
        x += gadv
    assert abs(x - width) < 0.02
    tw = float(run(harness, "--add", LATIN_FONT, "text_width", fid, 16, "Hello").strip())
    assert abs(tw - width) < 0.02
    # multi-byte UTF-8 byte clusters: "AéB" → bytes 0, 1..2, 3
    out2 = run(harness, "--add", LATIN_FONT, "shape", fid, 16, "AéB").strip().splitlines()
    rows2 = [l.split() for l in out2[1:]]
    assert [int(r[4]) for r in rows2] == [0, 1, 3]
    assert all(int(r[0]) > 0 for r in rows2)
    assert int(out2[0].split()[1]) == 3
    # width scales with size
    w2 = float(run(harness, "--add", LATIN_FONT, "text_width", fid, 32, "Hello").strip())
    assert abs(w2 - tw * 2) < 0.05


def test_kerning_pair_reduces_advance(harness):
    faces = list_faces(harness, "--add", LATIN_FONT)
    kern_faces = [f for f in faces if f["kern"] == 1]
    if not kern_faces:
        pytest.skip("this font has no legacy kern table")
    fid = kern_faces[0]["id"]
    w_a = float(run(harness, "--add", LATIN_FONT, "text_width", fid, 32, "A").strip())
    w_v = float(run(harness, "--add", LATIN_FONT, "text_width", fid, 32, "V").strip())
    w_av = float(run(harness, "--add", LATIN_FONT, "text_width", fid, 32, "AV").strip())
    assert w_av <= w_a + w_v + 1e-3
    # shape reports the same width after kerning
    out = run(harness, "--add", LATIN_FONT, "shape", fid, 32, "AV").strip().splitlines()
    assert abs(float(out[0].split()[3]) - w_av) < 0.02


def test_missing_glyph_fallback(harness):
    face = pick_latin_face(harness)
    fid = face["id"]
    out = run(harness, "--add", LATIN_FONT, "shape", fid, 16, "中").strip().splitlines()
    first = out[0].split()
    assert int(first[1]) == 1
    rows = [l.split() for l in out[1:]]
    assert int(rows[0][0]) == 0, "a missing character maps to .notdef (glyph 0)"
    assert float(rows[0][3]) >= 0.0
    assert float(first[3]) >= 0.0
    # invalid UTF-8 byte must not loop or crash
    proc = subprocess.run([str(harness), "--add", LATIN_FONT, "raw", str(fid), "1", b"\xff"],
                          capture_output=True)
    assert proc.returncode == 0
    assert float(proc.stdout.decode().strip()) >= 0.0


def test_ttc_collection_faces(harness):
    if not TTC_FONT or not TTC_FONT.endswith(".ttc"):
        pytest.skip("no .ttc font on this host")
    faces = list_faces(harness, "--add", TTC_FONT)
    assert len(faces) >= 2, f"expected multiple faces in {TTC_FONT}"
    assert all(f["upem"] >= 16 for f in faces)
    assert all(f["num_glyphs"] > 0 for f in faces)


def test_add_missing_file_fails(harness):
    proc = subprocess.run([str(harness), "--add", "/nonexistent/font.ttf", "list"],
                          capture_output=True, text=True)
    assert proc.returncode != 0
    assert proc.stdout.strip() == ""


def test_add_corrupt_file_rejected(harness, tmp_path):
    garbage = tmp_path / "garbage.ttf"
    garbage.write_bytes(b"not a font at all")
    proc = subprocess.run([str(harness), "--add", str(garbage), "list"],
                          capture_output=True, text=True)
    assert proc.returncode != 0
    assert proc.stdout.strip() == ""
    truncated = tmp_path / "truncated.ttf"
    truncated.write_bytes(Path(LATIN_FONT).read_bytes()[:120])
    proc = subprocess.run([str(harness), "--add", str(truncated), "list"],
                          capture_output=True, text=True)
    assert proc.returncode != 0
    assert proc.stdout.strip() == ""
