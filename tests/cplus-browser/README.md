# tests/cplus-browser

End-to-end and contract tests for the C+ port of Falco (`apps/cplus-browser`).
Zero external network: fixtures are static files; the golden capture tool
binds a loopback HTTP server on 127.0.0.1 only.

## Run

```bash
python3 -m pytest tests/cplus-browser
```

The suite builds `apps/cplus-browser/bin/cplus-browser` with `build.sh
--release` if it is missing, then checks:

- `test_scaffold.py` (Wave 0): CLI contract (`--version`, `--help`,
  `--selftest`, `render`/`open` stub exit codes 3/4, usage exit 1), the 23
  frozen `fc_*.hp` headers compile together, and the golden PNG corpus
  matches `fixtures/golden/manifest.json`.

Wave 1 adds `test_render.py`, `test_net.py`, `test_goldens.py` and the
upstream-test coverage map (`upstream_tests.json`); Wave 2 adds
`test_js.py` (the `--js-run` engine tests and page script execution,
with fixtures under `fixtures/js/`), `test_forms.py`, `test_window.py`.
`test_font_fallback.py` renders `fixtures/realworld/cjk.html` (Chinese,
Japanese, Korean, symbols) and checks that fallback glyphs produce distinct
ink instead of repeated tofu boxes.

`test_window_parity.py` renders the real-world fixtures (Hacker News with its
external stylesheet, example.com, a table page) over loopback HTTP with both
`render` and the headless window (`SDL_VIDEODRIVER=dummy` +
`CPLUS_BROWSER_DUMP_FRAME`) and asserts the window's page region is
pixel-identical to the CLI render: the window must apply the same standards-mode
gate as the CLI.

`test_perf.py` guards real-page performance: a generated page with 2,000
nodes and 2,000 CSS rules and the saved Hacker News fixture must render under
tolerant wall-clock budgets and deterministically.

`test_crash_hunt.py` holds the real-site crash regressions: the JPEG image
ownership double free (loopback PNG→JPEG sequence), long `@media` preludes
(`fixtures/regressions/long-media-query.html`) and non-ASCII JS/CSS byte
escapes (`fixtures/regressions/js-unicode-bytes.html`).

## Fixtures and goldens

- `fixtures/pages/*.html` — 14 static pages covering HTML structure,
  typography, selectors, box model, flex, grid, tables, floats/positioning,
  inline SVG, forms, entities/unicode, malformed HTML, gradients/shadows and
  nested lists.
- `fixtures/golden/*.png` — 800×600 renders of those pages produced by the
  upstream Falco binary (v1.0.0, commit `f0b4028`).
- `fixtures/golden/manifest.json` — upstream pin, binary sha256, per-page
  sha256/size/dimensions/timing and the command line used.
- `tools/capture_goldens.py` — the capture tool (loopback server + upstream
  binary). The local Falco build must exist at
  `~/.capy/work/falco-upstream/target/release/falco` (build with
  `cargo build --release --no-default-features --features "tls,real-tls"`).
- `tools/upstream-legacy-parser.patch` — the 3-line upstream patch applied
  before building for capture: upstream v1.0.0 sends non-SVG pages through
  `html::spec`, which drops `<body>` and renders blank; the patch restores
  the legacy parser the README describes. The manifest records
  `"binary_patch": "legacy-html-parser"`.

Re-capture goldens on macOS (requires the patched upstream binary):

```bash
python3 tests/cplus-browser/tools/capture_goldens.py
```
