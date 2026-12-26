# theos-reader tests

```sh
python3 -m pytest tests/theos-reader/test_theos_reader.py -q
```

Zero network. `setUpModule` runs `apps/theos-reader/build.sh` (C+ + SDL3 +
Cocoa menu shim + zlib on macOS) unless the binary exists and
`THEOS_SKIP_BUILD=1`. Every test gets an isolated `THEOS_STATE_DIR` (and a
temp docs directory), so the user's real library/settings are untouched.

What runs:

* **Headless (`TheosHeadlessTest`)**
  * `--selftest` (21 checks: open, index monotonicity, page-boundary lookup,
    arena reuse, wrap row/line round-trip, pagination math, search
    next/prev, bookmark/highlight in-memory, chapter ordering, goto
    line/percent, missing + binary error paths).
  * `--stats`, `--chapters` (top-level headings only), `--toc` (levels 1–3),
    `--search` (case-insensitive, no-match), `--bench-scroll`, `--version`,
    `--help`, release-binary match against `dist/`.
  * Error handling: missing file, empty file, binary blob, PDF, directory,
    chmod-000 locked file — exit code 2 with a specific stderr reason.
  * Encodings: UTF-16 BOM, UTF-8 BOM, CRLF, lone-CR newlines.
  * Import: HTML (title, heading TOC, entities, script/style stripped),
    EPUB (spine chapters, `<dc:title>`, search, corrupt ZIP and DRM
    rejection), Markdown heading levels.
  * Pagination: page totals, clamping past the last page, exact page slicing,
    wrapped pages (`--page-cols`) staying within the column width.
  * Persistence across processes: bookmarks, highlights (color validation,
    clear), reading position restore + `--no-restore` + `--goto percent`,
    settings validation + reset, library/recent ordering, missing-file flag,
    removal, directory import.
  * Large document: generated multi-MB book (30.5k lines) with timing
    ceilings for open/index, wrap+pages, page jump and full-text search.
* **GUI (`TheosGuiTest`, macOS)** — drives real SDL3 rendering through
  `--gui-shot` (BMP captures via `SDL_RenderReadPixels`) in reading, search,
  TOC, library, marks, paged, dark and help states; asserts the captures are
  valid BMPs of window size, differ across themes/modes, that GUI actions
  persist settings (theme) and window geometry, and that the live window
  process stays up while running.
