# cplus-browser — a tiny browser engine in C+

`cplus-browser` is the Modern C+ port of [Falco](https://github.com/poxk/Falco)
(poxk/Falco, MIT, v1.0.0, commit `f0b4028`): a from-scratch browser engine
that parses HTML, applies CSS, runs JavaScript, loads images and SVG, computes
layout (block / inline / flex / grid / table / float / absolute), paints to a
canvas, and writes a PNG or opens a live interactive window.

It is not a wrapper around WebKit, Gecko or Chromium — every module (HTML
tokenizer, CSS parser, arena DOM, layout engine, software canvas, PNG encoder,
fonts, JS VM, SVG renderer) is written in C+.

> **Status: Wave 1 static renderer complete + SDL3 window + JS engine core + forms.**
> The HTML/DOM/CSS/style/layout/paint/canvas/fonts/PNG/SVG/image/net modules
> render the 14-page fixture corpus with Falco golden geometry parity, and
> `open <url|file>` drives a real SDL3 window with browser chrome
> (Back/Forward/Reload/Home buttons, editable URL bar, status bar, link
> clicks, wheel/key scrolling, resize). Wave 2 now ships the JavaScript core
> (`src/js/fc_js_*.cp`): lexer, parser, tree-walking interpreter with
> closures / `this` / prototypes, and builtins (Object, Array, String,
> Number, Math, JSON, Date, Error, console). Inline `<script>` and external
> `<script src>` run in document order in both `render` and `open` through a
> minimal DOM bridge (`src/bindings/fc_bindings.cp`: getElementById,
> querySelector(All), innerText/textContent/innerHTML, attributes, tree
> mutation, style, document.write), and `--js-run <file.js>` executes a
> script standalone. Form controls are interactive in the window
> (`src/forms/fc_forms.cp`): focus/tab order, caret editing with selection,
> password masking, checkbox/radio/select widgets and GET/POST form submission
> with a scripted headless test hook. Remaining Wave 2 work
> (event loop/timers, fetch/XHR, WASM, web APIs) is tracked in
> [docs/plans/falco-port.md](../../docs/plans/falco-port.md).

## Build

Requires C+ 0.4.0-alpha (`c+` on `PATH`, or `CPLUS=/path/to/c+`), plus
Homebrew `openssl@3`, `zlib`, `brotli` for the render pipeline and `sdl3` for
the interactive window (`brew install openssl@3 brotli zlib sdl3`).  When
`libcurl` headers are available (macOS system libcurl; `libcurl4-openssl-dev`
on Linux) the renderer prefetches page subresources concurrently with a small
pthread pool; without it the same resources load serially.  Set
`CPBROWSER_PROFILE=1` to print per-stage timings (fetch, style, layout, paint,
PNG) on stderr.
`build.sh` links SDL3 via `pkg-config` (or `/opt/homebrew`), defines
`FC_HAVE_WINDOW`/`FC_HAVE_SDL3`, and simply builds without the window module
if SDL3 is missing.

```bash
# macOS / Linux
bash apps/cplus-browser/build.sh            # --release (default) or --debug
apps/cplus-browser/bin/cplus-browser --version

# Windows (PowerShell)
# apps/cplus-browser/build.ps1 — marked unsupported for now (Wave 1 adds
# OpenSSL/zlib/brotli which need a vcpkg or MSYS2 toolchain); see build.ps1.
```

`build.sh --release` also copies the binary to
`apps/cplus-browser/dist/cplus-browser-macos-arm64`.

System dependencies: Homebrew `openssl@3`, `zlib`, `brotli` and `sdl3`;
Linux `libssl-dev zlib1g-dev libbrotli-dev libsdl3-dev`.

## Usage

```
cplus-browser render <url|file> [OPTIONS]   render a page to a PNG (Wave 1)
cplus-browser open <url|file> [OPTIONS]     interactive SDL3 window
cplus-browser --selftest                    run built-in module self-tests
cplus-browser --js-run <file.js>            execute a script and print console output
cplus-browser --version | -V
cplus-browser --help | -h

OPTIONS
  -o, --out <path>    output PNG path (default: cplus-browser.png)
  --width <px>        viewport width (default 1200)
  --height <px>       viewport height (default 800)
  --bg <hex>          background colour 0xRRGGBBAA (default: 0xFFFFFFFF)
  --css <path>        external CSS merged above <style> tags
```

Upstream Falco's flag names are kept, so `cplus-browser page.html --out
page.png --width 800` works the same way.

```
$ cplus-browser --version
cplus-browser 0.1.0 (Falco 1.0.0 port, C+ 0.4.0)

$ cplus-browser --selftest
fc_base: arena init                         ok
...
fc_base: PASS (0 failures)
```

Exit codes: 0 ok · 1 usage · 2 input/read/fetch · 3 render · 4 window · 5 timeout.

## Interactive window (`open`)

```bash
cplus-browser open page.html                       # local file
cplus-browser open https://example.com             # URL (HTTP/HTTPS via fc_net)
cplus-browser open page.html --width 1200 --height 800
```

The window has a top toolbar (Back, Forward, Reload, Home buttons and an
editable URL bar), the page viewport, and a bottom status bar that shows the
hovered link URL (or the current URL / edit hint). The window title tracks
the current URL (`cplus-browser — <url>`).

| Input | Action |
| --- | --- |
| click a link | navigate (relative hrefs resolve against the current page) |
| click an `<input>` / `<textarea>` / `<select>` | focus it (caret, focus ring, option dropdown) |
| `Tab` / `Shift+Tab` | cycle focus through form controls, buttons and links |
| type text, `Backspace`, `Delete`, `←` / `→`, `Home` / `End` | edit the focused field; `Shift`+arrows or `Ctrl+A` select |
| click a checkbox / radio / select option | toggle / choose; disabled controls are ignored |
| `Enter` in a single-line input | submit the enclosing form (GET query or POST body) |
| click a `<button>` / `<input type=submit>` | submit the enclosing form |
| click the URL bar / `Cmd+L` / `Ctrl+L` / `F6` | edit the address (select all) |
| type text, `Backspace`, `←` / `→`, `Home` / `End` | edit the URL or file path |
| `Enter` in the URL bar | navigate; `Esc` cancels the edit |
| Back / Forward / Reload / Home buttons | history and reload |
| `Alt+←` / `Alt+→` (or `Cmd+←/→`) | back / forward |
| `r` / `F5` | reload the current page |
| `↑` / `↓`, `PgUp` / `PgDn`, `Space` / `Shift+Space`, `Home` / `End` | scroll |
| mouse wheel | scroll |
| `Esc` / `Cmd+W` / `Cmd+Q` | quit |

Resizing the window re-runs style/layout/paint at the new viewport width.
Standalone SVG files are wrapped in an HTML shell and rendered inline.

![cplus-browser interactive window](docs/screenshots/cplus-browser/window-chrome-hello.png)

Headless smoke (no display, SDL dummy driver, one presented frame; the same
test hook also dumps the composited window to PNG):

```bash
SDL_VIDEODRIVER=dummy CPLUS_BROWSER_MAX_FRAMES=1 \
  CPLUS_BROWSER_DUMP_FRAME=/tmp/frame.png \
  cplus-browser open page.html --width 900 --height 600
```

Scripted headless interaction (no display needed; `CPLUS_BROWSER_SCRIPT` runs
commands before the frame is presented, and `print` reports the focused
control's state):

```bash
SDL_VIDEODRIVER=dummy CPLUS_BROWSER_DUMP_FRAME=/tmp/frame.png \
  CPLUS_BROWSER_SCRIPT='click 60,65; type hello; key Tab; key Return; print' \
  cplus-browser open page.html --width 900 --height 600
```

Supported commands: `click X,Y`, `type TEXT`, `key NAME` (`Return`, `Tab`,
`Shift+Tab`, `Backspace`, `Delete`, arrows, `Home`, `End`, `Escape`, `Space`,
`Ctrl+A`), `focus #id|name`, `blur`, `select IDX`, `print`. Submitting a form
navigates the window (GET appends the URL-encoded query, POST sends the
`application/x-www-form-urlencoded` body).

## Module contract (`src/include/fc_*.hp`, frozen in Wave 0)

| Header | Wave | Module |
| --- | --- | --- |
| `fc_base.hp` | 0 | arena, interned strings, colours, rects (implemented) |
| `fc_cli.hp` | 0 | CLI options, commands, exit codes (implemented) |
| `fc_dom.hp` | 1 | arena DOM tree (`fc_node_id`) |
| `fc_html.hp` | 1 | HTML5 tokenizer, tree builder, encoding, serializer |
| `fc_css.hp` | 1 | CSS parser, Selectors 4, media queries, values |
| `fc_style.hp` | 1 | cascade, UA stylesheet, computed style |
| `fc_layout.hp` | 1 | box tree: block/inline/flex/grid/table/float/positioned |
| `fc_canvas.hp` | 1 | RGBA canvas, gradients, shadows, compositing |
| `fc_fonts.hp` | 1 | sfnt fonts, metrics, glyph rasterizer, shaping |
| `fc_png.hp` | 1 | PNG encoder + CRC32 |
| `fc_paint.hp` | 1 | paint tree → canvas |
| `fc_svg.hp` | 1 | SVG parser + renderer |
| `fc_image.hp` | 1 | image decoders + loader cache |
| `fc_net.hp` | 1 | HTTP(S) fetch, cookies, redirects, inflate |
| `fc_js.hp` | 2 | JavaScript VM (values, lexer, parser, bytecode, eval) |
| `fc_bindings.hp` | 2 | JS ↔ DOM bindings |
| `fc_window.hp` | 2 | interactive SDL3 window |
| `fc_forms.hp` | 2 | form state, focus, editing, submit (implemented) |
| `fc_wasm.hp` | 2 | WebAssembly parser/validator/interpreter |
| `fc_webapi.hp` | 2 | Web Platform APIs |
| `fc_webruntime.hp` | 2 | event loop, fetch/XHR, WebGL |
| `fc_security.hp` | 2 | origin/SOP/CORS, CSP, certs, permissions |
| `fc_media.hp` | 2 | media probe/decode |

Data model: `uint32_t` ids into flat arenas (`fc_arena`), interned string ids
(`fc_intern`), no raw pointers across module boundaries. `fc_net` is the only
module allowed to open sockets or files for page content.

## Tests

```bash
python3 -m pytest tests/cplus-browser
```

`tests/cplus-browser/test_scaffold.py` checks the CLI contract, that all 23
frozen headers compile together, and that the 14 golden PNGs match
`fixtures/golden/manifest.json`. Zero network: fixtures are static files.

Golden PNGs were captured with the upstream Falco binary (v1.0.0, `f0b4028`)
by `tests/cplus-browser/tools/capture_goldens.py`, which serves
`fixtures/pages/` on a loopback HTTP server and renders each page at 800×600.
Rebuild upstream and re-capture with:

```bash
cd ~/.capy/work/falco-upstream && cargo build --release --no-default-features --features "tls,real-tls"
python3 tests/cplus-browser/tools/capture_goldens.py
```

Note: the capture applies `tools/upstream-legacy-parser.patch` to upstream
before building, because upstream v1.0.0 routes non-SVG pages through its
unfinished `html::spec` parser, which drops `<body>` and renders blank. The
manifest records this as `"binary_patch": "legacy-html-parser"`.

## Real-world layout (standards mode)

The render pipeline runs in **standards mode** for modern pages: documents
with a `<meta name="viewport">`, an external stylesheet/script, or fetched
subresources. Standards mode uses browser UA defaults (tables as
`table`/`table-row`/`table-cell`, `<center>` alignment, `body` margin), real
inline formatting with wrapping and line boxes, `max-width`/`margin: auto`
block centering, HTML presentational hints (`bgcolor`, `align`, `width`,
`colspan`, `valign`) and content-sized table columns with `colspan` support.

Static pages without those markers keep the upstream Falco compatibility
layout so the 14 golden fixtures stay byte-identical.
`tests/cplus-browser/test_realworld.py` covers saved snapshots of Hacker News,
example.com and a table page.

The interactive window (`open`) uses the same standards gate as `render`:
the document is inspected after scripts and subresource collection, and the
same style/CSS/layout mode switches are applied before parsing.  A page in the
window is therefore pixel-identical to the CLI render for the same viewport
(the window's page viewport is the frame height minus the 38 px toolbar and
22 px status bar).  `tests/cplus-browser/test_window_parity.py` locks this in
by rendering HN, example.com, a table page and a legacy fixture both ways
headlessly and comparing the frame's page region against the CLI PNG.

## Font fallback

Text shaping resolves each Unicode scalar through the requested face first;
when its cmap lacks the code point, `src/fonts/fc_font_fallback.cp` walks a
cached deterministic fallback chain (preferred CJK/symbol families, then the
path-sorted font DB) and uses the first face with a drawable `glyf` outline.
The winning face supplies the glyph bitmap, advance and metrics, and the
mapping is cached per (primary family, code point). CFF-only and color-bitmap
(sbix/CBDT) faces are skipped because the rasterizer draws TrueType outlines
only. Chinese, Japanese, Korean and symbol/emoji text therefore render real
glyphs instead of the primary face's `.notdef` tofu box.
`tests/cplus-browser/test_font_fallback.py` renders a CJK + symbol page and
asserts distinct glyph coverage per band; `test_fonts.py` exercises the
fallback span API and cache.

## Screenshot

![cplus-browser Wave 0 selftest and CLI](docs/screenshots/cplus-browser/wave0-selftest.png)

Terminal capture: `docs/screenshots/cplus-browser/wave0-selftest.png`
(relative path from this README:
`../../docs/screenshots/cplus-browser/wave0-selftest.png`).

## Roadmap

- **Wave 0 (done):** plan, 23 frozen headers, CLI stub, `fc_base`, golden corpus.
- **Subresources:** external `<link rel="stylesheet">` and `@import` (document order, `media` attribute, resolved against the page or stylesheet URL), `<img src>`, `srcset`/`<picture>`, CSS `url(...)` backgrounds, `data:` URIs and `@font-face` sources are fetched through `fc_net` and cached per page. A per-page budget (`CPLUS_BROWSER_MAX_SUBRES`, request timeout and page deadline) bounds large pages and reports skipped loads on stderr.
- **Wave 1:** static renderer — html/dom/css/style/layout/paint/canvas/fonts/png/svg/image/net/cli, golden PNG parity.
- **Wave 2 (window + JS core + forms shipped):** SDL3 interactive window with
  browser chrome, the fc_js engine (parser/interpreter/builtins) with page
  script execution, and fc_forms (focus/tab order, caret editing, selection,
  password masking, checkbox/radio/select widgets and GET/POST form submit)
  are done; event loop/timers, fetch/XHR, WASM, web APIs and extended DOM
  bindings remain.

Full inventory, stream ownership, test/benchmark plans and risks:
[docs/plans/falco-port.md](../../docs/plans/falco-port.md).

## License / notices

The port follows upstream Falco (MIT). See `NOTICE.md` in this folder.
