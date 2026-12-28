# Falco → Modern C+ port plan (`cplus-browser`)

Status: **Wave 0 scaffold** (plan + headers + CLI stub + golden capture; no Wave 1 code yet).
Project: `apps/cplus-browser` — binary `cplus-browser-macos-arm64`, headers `fc_*.hp`.
Upstream: <https://github.com/poxk/Falco> (MIT), pinned at
`f0b4028` ("Falco v1.0.0 — Full browser engine"), measured on 28 Dec 2026 from a
local clone at `~/.capy/work/falco-upstream`. Toolchain: C+ 0.4.0-alpha
(`~/.capy/work/cplus-sdk-0.4.0`).

> Falco is a tiny browser engine written from scratch in Rust: a WHATWG HTML5
> tokenizer + tree builder, CSS parser + cascade + Selectors 4, a custom
> JavaScript VM with a baseline JIT, SVG + images, layout (block / inline /
> flex / grid / table / float / absolute), paint → canvas → PNG, a live
> interactive window (scroll, click links, fill forms, navigate), WebAssembly,
> and 34 Web Platform APIs. It renders to a PNG file or a window.
> `cplus-browser` is its C+ port: same pipeline, same CLI behaviour, same
> golden PNGs.

Naming: **`cplus-browser`** is the human/interactive Falco port (this project).
`cplus-browser-agent` is the separate headless Blood Browser port owned by
other threads. Headers use the `fc_*` prefix (Falco C+ / `fc_base.hp` …).

---

## 1. Upstream inventory at a glance

| Measure | Value |
| --- | ---: |
| `.rs` source files under `src/` | 131 |
| Lines of Rust (all `.rs`) | 77,381 |
| Top-level module dirs under `src/` | 19 (+ 6 root `.rs` files) |
| In-source unit tests (`#[test]`) | 800 attributes in source; 795 compiled in the lib test binary — **762 passed, 0 failed, 33 ignored** (measured on this Mac, release test binary) |
| `tests/` directory | none — every test is an in-source `#[cfg(test)] mod tests` |
| Release binary (macOS arm64, `tls,real-tls`, no `real-video`) | 6,941,456 bytes (6.6 MiB), stripped |
| Render time, hello world (this Mac, release) | ~15–60 ms per fixture, PNG encode included |
| Cargo runtime dependencies | 26 direct crates (see §2.3) |
| License | MIT |

### 1.1 Module inventory (measured `wc -l` at `f0b4028`)

"Wave" = when the module is ported: **W1** static renderer, **W2** JS +
interactive/breadth, **skip** not ported (documented in the README).

| Module (`src/…`) | Files | LOC | `#[test]` | Role | Wave & note |
| --- | ---: | ---: | ---: | --- | --- |
| `html/` | 7 | 6,797 | 47 | Legacy HTML tokenizer + tree builder (the render pipeline parser), plus `html/spec` (6 files, 6,067 LOC, 39 tests): WHATWG §13.2 80-state tokenizer, 22 insertion modes, adoption agency, foster parenting, encoding sniffing, XML. | **W1-2** — spec tokenizer/tree builder + entities + encoding + serializer; the legacy fast parser is an internal detail. |
| `dom/` | 6 | 2,808 | 25 | Legacy `Node` enum + `dom/spec` (5 files, 2,598 LOC, 25 tests): MutationObserver, Shadow DOM, custom elements, accessibility tree. | **W1-2** — arena `fc_node` tree; spec features (`dom/spec`) deferred to W2 bindings. |
| `css/` | 7 | 5,502 | 77 | CSS parser, selectors L4 (`:is/:where/:not/:has`, `:nth-*`), `@media`, `@keyframes`, `@font-face`, `@layer`, `@container`, logical properties, counters, filters, clip-path; `css/spec` (4 files, 2,420 LOC, 44 tests) is the spec replacement. | **W1-3 / W1-4** — parse + selectors + media + values + UA sheet. |
| `style/` | 2 | 2,447 | 3 | Cascade, specificity, UA stylesheet, inheritance, computed values, flex/grid props, animation interpolation. | **W1-4** — cascade → `fc_computed` arena. |
| `layout/` | 5 | 2,656 | 3 | Block, inline, flex, grid, table, float, absolute/relative, box-sizing, units, writing modes. | **W1-6** — block/inline/flex/grid/table/float/positioned. |
| `paint/` | 5 | 1,681 | 20 | Canvas, text rasterization (ab_glyph), gradients, shadows, alpha compositing, border-radius, text shaping helpers. | **W1-7** (+ W1-1 canvas, W1-5 fonts). |
| `canvas/` | 1 | 727 | 5 | Canvas 2D API surface (`getContext('2d')` backing store). | **W1-1** core canvas; JS binding in W2. |
| `png/` | 1 | 117 | 1 | Hand-written PNG encoder (zlib stream + CRC32). | **W1-1** — `fc_png.cp`, deterministic. |
| `fonts` (inside `paint/`) | — | — | — | TrueType rasterization via `ab_glyph`; shaping via `rustybuzz`/`ttf-parser` (`paint/text_shaping.rs`, `paint/harfbuzz_shaping.rs`). | **W1-5** — own sfnt/`cmap`/`glyf` + metrics + glyph cache; shaping (GSUB/GPOS/bidi) Wave 2. |
| `svg/` | 3 | 2,019 | 8 | SVG parser + renderer: paths, shapes, gradients, stroke/fill, `<use href>`, viewBox. | **W1-8** — `fc_svg.cp`. |
| `image/` | 1 | 253 | 2 | Image loader (HTTP, `data:`, local files) + cache + nearest-neighbor scaling; decoders come from the `image` crate (PNG/JPEG/GIF/BMP/WebP/ICO/TIFF/TGA/DDS/AVIF). | **W1-8** — own decoders for PNG/JPEG/GIF/BMP/WebP (+TIFF/TGA/DDS/ICO); AVIF → W2 or skip. |
| `net/` | 5 | 965 | 9 | HTTP/1.1 fetch (`ureq`), cookies, redirects, cache, WebSocket frame parser, HTTP/2 helpers. | **W1-9** — own HTTP/1.1 over POSIX sockets + OpenSSL, gzip/deflate/brotli, cookies, redirects. |
| `media/` | 1 | 226 | 0 | Media-query helpers (imported by CSS), no decoder. | **W1-4** (folded into CSS media evaluation). |
| `tjs/` | 14 | 11,804 | 121 | Custom JavaScript VM: lexer, parser (2,031 LOC), interpreter, bytecode VM, value model (NaN-boxed), builtins, 80 tests in `tjs/mod.rs`. `tjs/jit` (6 files, 3,187 LOC, 30 tests): x86-64 baseline JIT, type specialization, inline caches, deopt. | **W2-1 / W2-2** — interpreter first, JIT out of scope for the C+ port (arm64 Linux/macOS showcase). |
| `tjs_ext/` | 1 | 984 | 14 | Symbol, BigInt, Promise, microtasks, Map/Set, WeakMap/WeakSet, Reflect. | **W2-2** |
| `js_tjs.rs`, `js_runner.rs` | 2 | 2,214 | — | JS ↔ DOM bindings (document, console, alert, `onclick`, `fetch`, storage, event loop hooks) + script execution. | **W2-4** — `fc_bindings.cp`. |
| `wasm/` | 8 | 5,963 | 59 | WebAssembly parser, validator, stack interpreter, SIMD, bulk memory, reference types, JS API. | **W2-3** — full interpreter; SIMD/refs after MVP. |
| `web_api/` | 37 | 17,062 | 224 | 34 Web Platform APIs: Crypto, Intl, Temporal, IndexedDB, Compression, Workers, URLSearchParams, AbortController, Typed OM, Houdini, WebAudio, Service Workers, WebRTC, WebGPU, WebCodecs, WebTransport, WebUSB/Serial/Bluetooth, Notifications, Gamepad, Speech, Proxy, MathML, WOFF/WOFF2, HSTS, DNS, WebAuthn. | **W2-6** — port the real ones (crypto, intl, temporal, storage, text/url, compression, workers); skip/document the stubs (WebGPU, WebRTC, WebCodecs, WebTransport, hardware). |
| `web_runtime/` | 11 | 5,504 | 65 | `fetch()`/XHR + Promise, event loop (tasks, microtasks, timers, rAF), HTTP/2 client, WebGL headless context, video, MSE, EME, NDSD. | **W2-5** — event loop + fetch/XHR + Promise; HTTP/2 and WebGL later. |
| `window/` | 1 | 1,468 | 0 | Interactive live window (`minifb`): address bar, page viewport, status bar, scroll, click links, focus/typing, forms, history. | **W2-7** — SDL3 window + `fc_forms.cp`. |
| `security/` | 9 | 4,475 | 109 | Origin/SOP, multi-process, seccomp sandbox, CSP, TLS certificate chain, HSTS, permissions, extensions, DevTools JSON. | **W2-8** — origin/CORS, CSP, cert validation via OpenSSL; sandbox opt-in. |
| `main.rs`, `lib.rs`, `multiprocess.rs`, `wpt_runner.rs` | 4 | 1,709 | — | CLI, render pipeline (`render_with_base_url`), process isolation, WPT harness. | **W1-10** (`fc_cli.cp`, `main.cp`); WPT runner skip. |
| **Total** | **131** | **77,381** | **800** | | |

Nested spec subtotals are included in their parent rows: `html/spec` 6,067 LOC,
`css/spec` 2,420, `dom/spec` 2,598, `tjs/jit` 3,187.

### 1.2 Public CLI surface (from `src/main.rs`)

```
falco <input> [OPTIONS]          # render a file/URL to PNG (default falco.png)
falco --window                   # live interactive window instead of PNG
falco --server [--port 8899]     # HTTP render server: GET /, GET /render?url=
falco --js-run <file.js>         # execute a JS file and exit (exit 4 on error)
falco -h | --help
falco -V | --version

OPTIONS
  --css <path>       external CSS merged above <style> tags
  --out <path>       output PNG path (default falco.png)
  --width <px>       viewport width (default 1200)
  --height <px>      viewport height (default 800; canvas grows if taller)
  --bg <hex>         background colour 0xRRGGBBAA (default 0xFFFFFFFF)
  --window           interactive mode
  --sandbox          opt-in process sandbox (seccomp / Job Object)
  --server, --port
```

Exit codes: 0 ok, 1 missing input / usage, 2 fetch/read failure, 3 render or
window failure, 4 JS-run failure, 5 server bind failure.
Interactive keys: `q`/Esc quit, `r` reload, arrows/PgUp/PgDn/Home/End/`g`/`G`
scroll, wheel scroll, click `<a href>` follows the link, `F6` address bar,
`Tab`/`Shift+Tab` focus cycle, `Enter` submit, `Alt+←`/`Alt+→` history.
Headless fallback: `--window` without a display falls back to PNG with a warning.

The C+ CLI keeps the same option names and adds two explicit subcommands
(`render <url|file> -o out.png`, `open <url|file>`), plus `--selftest`,
`--version`, `--help` (frozen in `fc_cli.hp`):

```
cplus-browser render <url|file> [-o out.png] [--width N] [--height N]
                                [--bg 0xRRGGBBAA] [--css file]
cplus-browser open <url|file> [--width N] [--height N]
cplus-browser --selftest | --version | --help
```

Exit codes: 0 ok, 1 usage, 2 input/read/fetch, 3 render, 4 window, 5 timeout.
A bare `<input>` (no subcommand) is treated as `render`, matching upstream.

### 1.3 What the 800 in-source tests check

Falco has no `tests/` directory: every test is a `#[cfg(test)] mod tests` in
the module it covers. 800 `#[test]` attributes in source; the compiled lib
test binary lists 795 of them and runs **762 passed, 0 failed, 33 ignored**
(measured on this Mac; the ignored ones are mostly x86-64 JIT tests and
network XHR cases). The README's "665 passing" badge is stale.

| Area | Tests | What they assert |
| --- | ---: | --- |
| HTML tokenizer/tree/spec/encoding/entities | 47 | tag/attr parsing, duplicate attrs, implicit close, charrefs, encoding sniffing, serializer round-trip |
| DOM + spec DOM (observer, shadow, custom elements, a11y) | 25 | node mutation records, slots, lifecycle callbacks, role/name computation |
| CSS parse + selectors + cascade + @-rules | 77 | selector matching, specificity, `:has/:is/:where`, `@media`, `@layer`, computed values, gradients, filters |
| Style cascade | 3 | UA defaults, inheritance, cascade order |
| Layout | 3 | block/inline/flex/grid/table geometry |
| Paint / canvas / text shaping | 25 | blending, rounded rects, gradients, glyph raster placement |
| SVG | 8 | path parsing, shapes, gradients, `<use>` |
| PNG | 1 | encoder round-trip / CRC |
| Image | 2 | format sniffing + scale |
| Net (cookies, redirect, cache, ws, http2) | 9 | RFC 6265 jar, redirect loops, cache keys, WS frames |
| JS VM `tjs` + JIT + `tjs_ext` | 135 | lexer/parser/VM semantics, closures, generators, BigInt, Promise, Map/Set, type specialization (JIT) |
| WebAssembly | 59 | LEB128, sections, validation, every MVP op, SIMD, bulk memory, refs, JS API |
| Web APIs | 224 | Crypto SHA, Intl formats, Temporal math, storage, URLSearchParams, workers, HSTS, DNS, WebAuthn, … |
| Web runtime | 65 | fetch promises, XHR, event loop ordering, HTTP/2 frames, video/MSE/EME state machines |
| Security | 109 | SOP/CORS, CSP directives, cert chains, permissions, extension match patterns, DevTools JSON |

The port treats these 800 tests as the **oracle**: each becomes a table-driven
`--selftest` case (or a Python test) in the owning module, named after the
upstream test so coverage can be diffed.

### 1.4 Feature summary

- **HTML**: WHATWG §13.2 tokenizer + tree builder (adoption agency, foster
  parenting, `<template>`), 50+ named entities, whitespace collapsing, XML
  parser, BOM/charset/`<meta>` encoding detection (UTF-8/16, Windows-1252),
  auto-close rules, innerHTML/outerHTML serialization.
- **DOM**: spec nodes, MutationObserver, Shadow DOM + slots, custom elements,
  accessibility tree.
- **CSS**: Selectors L4, cascade origins/layers/specificity, `!important`,
  shorthands, `rgb/rgba/hsl`, named colours, lengths px/em/rem/pt/%/vw/vh,
  `var()`, `calc()`, `linear-gradient()`, `radial-gradient()`, `@media`,
  `@keyframes`, `@font-face`, `@layer`, `@container`, counters, containment,
  filters, clip-path.
- **Layout**: block, inline (wrapping + baselines), flex (direction, wrap,
  justify, align, gap, grow/shrink/basis), CSS grid (tracks, `fr`, `auto`,
  `minmax()`, `repeat()`, placement, gap), table (rows/cells/collapse),
  floats + clear, inline-block, absolute/relative positioning, writing modes,
  box-sizing.
- **Paint**: backgrounds, gradients, borders + radius, box-shadow, opacity,
  text (TrueType rasterization, bold/italic synthesis), alpha compositing,
  SVG (paths, shapes, gradients, stroke/fill, `<use>`), hand-written PNG
  encoder.
- **Images**: HTTP/`data:`/file; PNG, JPEG, GIF, BMP, WebP, ICO, TIFF, TGA,
  DDS, AVIF; CSS/attr sizing, nearest-neighbour scaling, broken-image box.
- **JavaScript** (`tjs` + `tjs_ext`): bytecode VM + baseline JIT, closures,
  generators, async/await, Symbol, BigInt, Promise + microtasks, Map/Set,
  WeakMap/WeakSet, Proxy, Reflect, typed arrays, RegExp, core builtins, DOM
  bindings, `fetch`/XHR/timers/event loop.
- **WebAssembly**: MVP interpreter, SIMD, bulk memory, reference types, JS API.
- **Web APIs**: 34 modules (Crypto, Intl, Temporal, IndexedDB, Compression
  Streams, Workers, MessageChannel, URLSearchParams, AbortController, CSS Typed
  OM, Houdini, WebAudio, Service Workers, WebRTC/WebGPU/WebCodecs/WebTransport
  stubs, WebUSB/Serial/Bluetooth stubs, Notifications, Gamepad, Speech,
  Proxy, MathML, WOFF/WOFF2, HSTS, DNS, WebAuthn).
- **Networking**: HTTP/1.1 (ureq), HTTP/2 parser, cookie jar, redirects,
  cache, WebSocket frames, gzip/deflate/brotli.
- **Security** (implemented, not enforced in the renderer upstream): SOP/CORS,
  process model, seccomp sandbox, CSP, TLS cert validation, HSTS, permissions,
  extensions, DevTools protocol.
- **Window**: address bar, scroll, link click navigation, form editing, focus
  ring, caret, hover URL status, history, reload, headless fallback.

Known upstream limitations (documented in its README): `html/spec`,
`dom/spec`, `css/spec` are "structurally complete but not wired into the
render pipeline"; the JIT is x86-64 only and `#[ignore]`d on macOS;
WebGPU/WebCodecs/WebRTC/WebTransport are API stubs; no real audio output.

---

## 2. Target architecture in awesome-c-plus

### 2.1 Project name and layout

```
apps/cplus-browser/                    (project "cplus-browser")
  build.sh  build.ps1  run.sh  README.md  NOTICE.md
  src/
    main.cp                            entry point + CLI dispatch (Wave 0)
    include/                           frozen .hp headers, one per module (23)
      fc_base.hp  fc_cli.hp
      fc_dom.hp  fc_html.hp  fc_css.hp  fc_style.hp  fc_layout.hp
      fc_paint.hp  fc_fonts.hp  fc_canvas.hp  fc_png.hp  fc_svg.hp
      fc_image.hp  fc_net.hp
      fc_js.hp  fc_bindings.hp  fc_window.hp  fc_forms.hp  fc_wasm.hp
      fc_webapi.hp  fc_webruntime.hp  fc_security.hp  fc_media.hp
    base/fc_base.cp                    Wave 0: arena, intern, colour, rect
    dom/ html/ css/ style/ layout/     Wave 1
    paint/ fonts/ canvas/ png/ svg/    Wave 1
    image/ net/ cli/                   Wave 1
    js/ bindings/ window/ forms/       Wave 2
    wasm/ webapi/ webruntime/          Wave 2
    security/ media/                   Wave 2
  shims/                               C shims for OS APIs (CoreText fonts, SDL3, zlib)
  bin/  dist/                          built binary (bin git-ignored; dist release)
tests/cplus-browser/
  fixtures/pages/*.html                14 static fixtures
  fixtures/golden/*.png + manifest.json  goldens rendered by upstream Falco
  tools/capture_goldens.py             loopback capture tool
  tools/upstream-legacy-parser.patch   the upstream patch used for goldens
  test_scaffold.py                     Wave 0 CLI + contract + golden checks
benchmarks/cplus-browser/              Wave 1/2 bench harness + results.md
docs/screenshots/cplus-browser/        terminal / window screenshots
```

### 2.2 Module boundaries and shared headers

- Every module's public surface lives in exactly one header under
  `src/include/` (`fc_<module>.hp`). All 23 headers are **written in Wave 0
  and frozen**; a stream that needs a change asks the integration owner
  (single-writer rule, §3).
- **Data model** — the same arenas + `uint32_t` ids as upstream and as the
  blood-browser port: `fc_arena` (flat byte buffer, aligned offsets),
  `fc_intern` (string table, ids for tag/attr/property names), `fc_node_id`,
  `fc_box_id`, `fc_rule_id` into flat vectors. No raw pointers cross module
  boundaries.
- **Ownership**: C+ classes/functions with explicit `fc_*_drop`; arenas own
  their buffer; interned strings outlive every arena that references them.
- **Capability discipline**: `fc_net` is the only module allowed to open
  sockets or files for page content; parse/style/layout/paint never see an fd
  or path. JS (Wave 2) reaches the network only through `fc_net.hp` and the DOM
  only through `fc_bindings.hp`.
- **Build**: `c+ -I src/include src/main.cp src/base/fc_base.cp … --release
  --no-werror --sanitize=none -o bin/cplus-browser`. Wave 0 needs no external
  libraries. Wave 1 links `-lssl -lcrypto -lz -lbrotlidec` (OpenSSL, zlib,
  brotli) for `net`/`png`; Wave 2 adds `-lSDL3`. System deps on macOS:
  Homebrew `openssl@3`, `zlib`, `brotli`, `sdl3`; on Linux: `libssl-dev`
  `zlib1g-dev` `libbrotli-dev` `libsdl3-dev`.
- Build note for C+ 0.4.0-alpha: `-I <dir>` is honoured only for headers
  included relative to the source file root (`#include "include/fc_*.hp"` from
  `src/main.cp`, `../include/fc_*.hp` from `src/<module>/`); all function
  pointers that can be null must carry `CPLUS_NULLABLE` (from
  `cplus/cplus.h`, included by `fc_base.hp`).

### 2.3 Library substitution map (Rust crate → C+)

| Upstream crate | Used by | Replacement in C+ |
| --- | --- | --- |
| `ureq` + `rustls`/`webpki-roots` (+ `flate2`, `brotli`) | net fetch | own HTTP/1.1 client over POSIX sockets + OpenSSL (`-lssl -lcrypto`), `zlib` (`-lz`), `libbrotlidec`; same shape as `apps/ccurl` |
| `image` (png/jpeg/gif/bmp/webp/ico/tiff/tga/dds/avif) | image decode | own decoders in `src/image` (`fc_image.cp`); PNG encoder is already hand-written upstream (`fc_png.cp`); AVIF deferred |
| `ab_glyph` | font rasterization | own sfnt parser + glyph outline → coverage rasterizer (`src/fonts`); system font enumeration via CoreText on macOS, directory scan on Linux |
| `rustybuzz` + `ttf-parser` | text shaping | Wave 1: `cmap` + advances + kerning; Wave 2: GSUB/GPOS + bidi + line breaking |
| `pico-args` | CLI | handwritten argument loop in `fc_cli.cp` (Wave 0 done) |
| `crc32fast` | PNG CRC | own table-driven CRC32 (`fc_png_crc32`, Wave 1) |
| `regex` | JS `RegExp` | own backtracking regex engine in `src/js` (Wave 2) |
| `minifb` | interactive window | SDL3 (`shims/fc_sdl3_shim.c`, `src/window`) |
| `base64` | `data:` URLs | own base64 (in `fc_net` / `fc_image`) |
| `anyhow` | errors | `int` return codes + stderr diagnostics (C+ convention) |
| `rand` | Math.random / crypto seeding | `/dev/urandom` + own PRNG (Wave 2) |
| `libc` + `seccompiler` | sandbox | optional `--sandbox` no-op on macOS; documented (Wave 2) |
| `h2`/`tokio`/`tokio-rustls`/`http` | HTTP/2, event loop | not ported in Wave 1; event loop is `fc_webruntime` (Wave 2), HTTP/2 later or skip |
| `openh264`/`glow`/`wgpu` | video/WebGL/GPU | skip — upstream marks them API stubs |

### 2.4 Wave 0 contract (what is frozen in this PR)

23 headers under `apps/cplus-browser/src/include/`:

| Header | Module | Wave | Surface (summary) |
| --- | --- | --- | --- |
| `fc_base.hp` | base | 0 | `fc_rect`, `fc_color`, `fc_arena`, `fc_intern`, colour parsing, rect helpers, selftest — **implemented** |
| `fc_cli.hp` | cli | 0 | `fc_cli_opts`, `fc_cli_parse`, `fc_cli_run`, exit codes — **implemented in `main.cp`** |
| `fc_dom.hp` | dom | 1 | `fc_node`, `fc_document`, create/append/remove, attributes, queries |
| `fc_html.hp` | html | 1 | `fc_html_decode`, `fc_html_parse`, fragment parse, serialize, entities, XML |
| `fc_css.hp` | css | 1 | `fc_stylesheet`, `fc_css_parse`, selector match, specificity, media, length |
| `fc_style.hp` | style | 1 | `fc_computed`, `fc_style_compute`, UA attach, per-node style |
| `fc_layout.hp` | layout | 1 | `fc_box`, `fc_layout_run`, paint order, document height |
| `fc_canvas.hp` | canvas | 1 | RGBA canvas, rects, rounded rects, gradients, shadows, blit, alpha draw |
| `fc_fonts.hp` | fonts | 1 | font DB, load/resolve, metrics, measure, glyph bitmap, shape |
| `fc_png.hp` | png | 1 | `fc_png_encode`, `fc_png_write`, `fc_png_crc32` |
| `fc_paint.hp` | paint | 1 | `fc_paint_ctx`, render, text/background/border/shadow/image/SVG |
| `fc_svg.hp` | svg | 1 | parse/drop/size/render, svgz gunzip |
| `fc_image.hp` | image | 1 | `fc_bitmap`, decode, cache+load, nearest scale |
| `fc_net.hp` | net | 1 | `fc_http_response`, fetch, file read, URL resolve, cookie jar, inflate |
| `fc_js.hp` | js | 2 | `fc_js_value`, VM, eval, drain, value helpers, host hooks |
| `fc_bindings.hp` | bindings | 2 | attach/detach, run document scripts, run file |
| `fc_window.hp` | window | 2 | `fc_window_opts`, open, display check, navigate/reload/back/forward |
| `fc_forms.hp` | forms | 2 | form state, focus cycle, key input, click, submit query |
| `fc_wasm.hp` | wasm | 2 | parse, validate, instantiate, call, JS attach |
| `fc_webapi.hp` | webapi | 2 | init/drop/register + subsystem register hooks |
| `fc_webruntime.hp` | webruntime | 2 | event loop, tasks, microtasks, timers, fetch/XHR/WebGL register |
| `fc_security.hp` | security | 2 | origin, same-origin, CORS, CSP, sandbox, cert verify, permission |
| `fc_media.hp` | media | 2 | probe, decode frame |

`fc_base` is the only module with code in Wave 0: `fc_arena_init/alloc/
reset/drop`, `fc_intern_init/put/id/str` (FNV-1a open-addressed table, id 0 is
`""`), `fc_color_parse` (`#rgb/#rrggbb/#rrggbbaa/rgb()/rgba()/named/
transparent`) + `fc_color_pack_rgba8`, `fc_rect_*`, and `fc_base_selftest`
(30 checks, invoked by `cplus-browser --selftest`).

---

## 3. Phased plan: waves, parallel workstreams, file ownership

Rules for every wave (same as the blood-browser port):

1. **One owner per path.** A stream edits only files inside the paths it owns.
2. `src/include/fc_*.hp`, `src/main.cp`, `build.sh`, `build.ps1`, `run.sh` are
   owned by the **integration owner** (the thread that opens the wave's PR).
   Streams request header changes in their report; the integration owner
   lands them before streams branch.
3. Each stream delivers source, a `fc_<module>_selftest()` reachable from
   `--selftest`, its slice of `tests/cplus-browser/`, and a note in its report.
4. A stream must leave `apps/cplus-browser/build.sh --debug` green when done.

### Wave 0 — plan, contracts, scaffold, goldens (this PR, 1 thread)

Deliverables (all in this PR):

- `apps/cplus-browser/{build.sh,build.ps1,run.sh,README.md,NOTICE.md}`,
  `src/main.cp` CLI stub, `src/base/fc_base.cp`, 23 frozen headers.
- `tests/cplus-browser/` skeleton: 14 fixture pages, golden PNGs from the
  upstream Falco binary (via loopback HTTP), `manifest.json`,
  `tools/capture_goldens.py`, `test_scaffold.py`.
- Golden capture note: upstream `f0b4028` routes non-SVG pages through
  `html::spec`, which (as built here) drops `<body>` and renders blank; the
  capture run applies `tools/upstream-legacy-parser.patch` (3-line patch in
  `src/lib.rs`) to use the legacy parser the README documents, and records
  `"binary_patch": "legacy-html-parser"` in the manifest. Without the patch
  every golden is a 800×600 white image.

Exit: `bash apps/cplus-browser/build.sh --release` builds the stub;
`cplus-browser --version`, `--help`, `--selftest` pass; `python3 -m pytest
tests/cplus-browser` passes; goldens committed.

### Wave 1 — static renderer (10 parallel streams)

Goal: `cplus-browser render <url|file> -o out.png` renders the golden corpus
through our own HTML → DOM → CSS → style → layout → paint → PNG pipeline, no
JS. Definition of done in §7.

| Stream | Owns (files) | Depends on | Delivers |
| --- | --- | --- | --- |
| **W1-1 base + canvas + PNG** | `src/base/`, `src/canvas/`, `src/png/` | `fc_base.hp`, `fc_canvas.hp`, `fc_png.hp` | Finish base selftests; RGBA canvas, fills, rounded rects, gradients, shadows, blits, alpha glyph draw; PNG encode (zlib stream, CRC32, deterministic) |
| **W1-2 dom + html** | `src/dom/`, `src/html/` | `fc_dom.hp`, `fc_html.hp` | Arena DOM + mutation/query helpers; WHATWG tokenizer (80 states), tree builder (22 modes, adoption agency, foster parenting), entities, encoding, serializer |
| **W1-3 css parse + selectors** | `src/css/fc_css_token.cp`, `fc_css_parse.cp`, `fc_css_selector.cp`, `fc_css_media.cp`, `fc_css_values.cp` | `fc_css.hp`, W1-2 ids | Tokenizer, declarations, shorthands, `@media`/`@keyframes`/`@font-face`/`@layer`, selectors L4, specificity, length/colour values |
| **W1-4 style cascade** | `src/css/fc_css_ua.cp`, `src/style/` | W1-3 | UA stylesheet, cascade order, `!important`, inheritance, computed values → `fc_computed` arena |
| **W1-5 fonts** | `src/fonts/`, `shims/fc_fonts_shim.c` | `fc_fonts.hp` | sfnt/TTC parse, `cmap`, `glyf` outlines, metrics, glyph coverage rasterizer + cache, CoreText/dir system font lookup, advances |
| **W1-6 layout** | `src/layout/` | W1-4, W1-5 | Box arena; block, inline + line breaking, flex, grid, table, float, positioned, replaced boxes; viewport + grow height |
| **W1-7 paint** | `src/paint/` | W1-6, W1-1, W1-5 | Paint order walk, backgrounds, borders, radius, shadows, text runs, images, inline SVG hook → canvas |
| **W1-8 svg + image** | `src/svg/`, `src/image/` | W1-1, W1-9 transport | SVG parser/renderer (paths, shapes, gradients, `<use>`, viewBox); PNG/JPEG/GIF/BMP/WebP decoders, `data:` + file + HTTP loading, nearest scaling |
| **W1-9 net** | `src/net/` | `fc_net.hp` | HTTP/1.1 GET over POSIX sockets + OpenSSL, redirects, gzip/deflate/brotli, cookies, URL resolve, file read |
| **W1-10 CLI (integration owner)** | `src/main.cp`, `src/cli/`, `build.sh`, headers | all | Options grammar (subcommands + upstream flags), render pipeline wiring, `--selftest`, exit codes, `--css`, `--bg`, `--width/--height` |

Sizing: ~55–70k LOC of C+ (html+dom ~9k, css+style ~10k, fonts ~5k, layout
~9k, paint ~5k, svg+image ~7k, net ~4k, canvas+png ~3k, cli ~1.5k, tests
~10k). Critical path: W1-2 → W1-3 → W1-4 → W1-6 → W1-7 → goldens.

### Wave 2 — JS engine, interactive window, forms, breadth (9 streams)

Goal: `open <url>` opens a live SDL3 window with scrolling, link clicks,
forms and navigation; `<script>` executes; `--selftest --js` runs the ported
JS tests.

| Stream | Owns | Depends on | Delivers |
| --- | --- | --- | --- |
| **W2-1 JS core** | `src/js/fc_js_{value,lexer,parser,bytecode,vm,opcodes}.cp` | `fc_js.hp` | Values (64-bit tagged), lexer, parser (AST arena), bytecode compiler, interpreter/VM |
| **W2-2 JS builtins** | `src/js/fc_js_{object,array,string,number,math,json,date,regexp,promise,mapset,symbol,bigint,typedarray,generator,async}.cp` | W2-1 | Standard builtins, RegExp engine, Promise + microtasks, Map/Set, Symbol/BigInt, generators, async/await; `tjs_ext` equivalents |
| **W2-3 WASM** | `src/wasm/` | W2-1 | Parser, validator, interpreter (MVP + bulk memory + refs + SIMD), JS API |
| **W2-4 bindings** | `src/bindings/` | W2-1, `fc_dom.hp` | `window`/`document` API, innerHTML/outerHTML, style property, events, console, timers, storage, history, location |
| **W2-5 web runtime** | `src/webruntime/` | W2-1, W1-9 | Event loop (tasks, microtasks, timers, rAF), fetch + XHR with Promises, WebGL headless stub |
| **W2-6 web APIs** | `src/webapi/` | W2-1 | Crypto (SHA/randomUUID), Intl, Temporal, IndexedDB, Compression Streams, Workers, URLSearchParams, AbortController, TextEncoder/Decoder; stubs documented |
| **W2-7 window + forms** | `src/window/`, `src/forms/`, `shims/fc_sdl3_shim.c` | W1 pipeline, W2-4 | SDL3 window: address bar, scrollbars, status bar, link clicks, history, reload, focus ring, caret, typing; `fc_forms`: focus cycle, edit, checkbox, submit |
| **W2-8 security** | `src/security/` | W1-9, W2-1 | Origin/SOP/CORS, CSP enforcement, cert validation (OpenSSL), permissions, constants for sandbox |
| **W2-9 tests + bench** | `tests/cplus-browser/` (JS + window tests), `benchmarks/cplus-browser/` | W1, W2 | Port of the 800 upstream tests into `--selftest` groups; golden PNG comparison suite; window smoke test; benchmark harness + results.md |

Sizing: ~70–95k LOC of C+ (js core ~12k, builtins ~14k, wasm ~6k, bindings
~6k, webruntime ~5k, webapi ~12k real subset, window+forms ~6k, security
~3k, tests ~10k). The JS engine is the single largest risk (§6, R1).

### Wave 3+ (deferred, not in this plan)

HTTP/2 client, WebGL/GPU, video/audio, AVIF, WOFF2, service workers/workers
threads, DevTools protocol, WPT runner. Each is a separate decision once
Waves 1–2 land.

---

## 4. Test plan

All tests live in `tests/cplus-browser/` (pytest/unittest, **zero external
network**; loopback HTTP server started in-process).

1. **Upstream oracle — the 800 unit tests.** Every `#[test]` in upstream
   becomes a named case in the owning module's `fc_<module>_selftest()`
   (called by `cplus-browser --selftest [--module <name>] [--js]`), or a
   pytest case where the behaviour is process-visible. A coverage map
   `tests/cplus-browser/upstream_tests.json` lists upstream file → test name →
   C+ case name so reviewers can diff. Gate: ≥ 95% of the non-ignored tests
   ported and passing in the module's wave; the 33 `#[ignore]`d JIT tests are
   documented as out of scope (no JIT in the C+ port).
2. **Golden PNG corpus** — 14 fixtures under `fixtures/pages/` (hello,
   typography, selectors, box-model, flex, grid, table, floats/positioning,
   svg, forms, entities/unicode, malformed HTML, gradients/shadows, nested
   lists), captured from the upstream binary (v1.0.0, `f0b4028`, loopback
   server, 800×600 viewport; the canvas grows to document height — 600–888px) into `fixtures/golden/*.png` with `manifest.json`
   (sha256, size, upstream commit, command, timing). Comparison metric:
   exact dimensions, then per-pixel MAE over RGBA and fraction of pixels
   within ±16/255. Acceptance: MAE ≤ 2.5% and ≥ 98% pixels within tolerance
   for CSS fixtures in Wave 1 (font rasterization differences accounted for
   in the text fixtures); per-page numbers printed.
3. **CLI contract** — `render`/`open`/`--selftest`/`--version`/`--help`,
   default output path, `--width/--height/--bg/--css`, exit codes 0/1/2/3/4/5,
   bare `<input>` treated as render, unknown flag → usage.
4. **HTML conformance** — vendor a pinned subset of `html5lib-tests`
   (tree-construction + tokenizer JSON, fetched by a tools script, never
   committed) run through `cplus-browser --selftest --html5lib <dir>`; gate
   ≥ 95% in Wave 1.
5. **Network loopback** — redirects, chunked, gzip/deflate/br, cookies,
   404/500, timeout, large bodies, `data:` URLs, local file loading.
6. **Determinism** — fixed viewport, no timers/animations in fixtures; goldens
   are stable across runs (verify by re-running capture on the same host).
7. **Window smoke (Wave 2)** — SDL3 window opens with `--headless` guard,
   scroll/click/form keys drive the expected state transitions (unit-tested
   through `fc_forms` / `fc_window` state without a display).
8. **CI shape** — `scripts/test-all.sh` runs `python3 -m pytest
   tests/cplus-browser` after `build.sh`; no network.

---

## 5. Benchmark plan

`benchmarks/cplus-browser/bench.py` measures the release binary on this Mac
(M-series arm64) against the upstream Falco binary built here
(`cargo build --release --no-default-features --features "tls,real-tls"`,
6.6 MiB) and records the machine specs in `results.md`.

| Benchmark | Method | Metrics |
| --- | --- | --- |
| Render latency, 14 fixtures | `render fixture -o /tmp/out.png` ×5, median per page | wall ms, peak RSS (`wait4`) |
| Start-to-hello-screenshot | `render hello.html -o out.png` ×20 | median ms |
| Large page | 2 MB synthetic HTML, 20k nodes | ms, peak RSS MB |
| Throughput | 14 fixtures × 5 in one shell loop | pages/s |
| Binary size | `ls -l bin/cplus-browser` | bytes |
| Memory | heavy page RSS | MB |
| (Wave 2) JS kernel | upstream `tjs` test kernels run via `--selftest --js` | ms |

Comparison wording follows CREW.md: the C+ port is **faster** or **slower**
than upstream — never "loses". Upstream's README numbers (Linux Ryzen 5
5600X: 46 ms example.com, 110–116 ms fixture, 12 ms hello) are quoted only as
context, since they were not measured on this Mac.

---

## 6. Risk register

| # | Risk | Likelihood | Impact | Mitigation | Call |
| --- | --- | --- | --- | --- | --- |
| R1 | **JavaScript engine** — `tjs` + `tjs_ext` + `js_tjs` + `web_api` + `web_runtime` is ~39k LOC of Rust (tjs 11.8k, jit 3.2k, ext 1k, web_api 17k, webruntime 5.5k, bindings 2.2k). Porting a bytecode VM + builtins + 34 APIs is the single biggest item. | Certain | Blocks `<script>` pages, `open` interactivity on dynamic sites | Wave 1 ships the complete static renderer first (genuinely useful for PNG rendering); Wave 2 scopes the JS engine to interpreter-only (no JIT), core builtins + DOM bindings + fetch/timers, and ports real Web APIs only (crypto/intl/temporal/storage/workers), documenting the stubs. Gate on the 135 upstream `tjs` tests + a JS golden set. | **Be honest:** a full 1:1 port of all 34 Web APIs is out of scope; Wave 2 ships a working scriptable browser, not Chrome parity |
| R2 | Fonts — upstream uses `ab_glyph` + `rustybuzz`; C+ needs its own sfnt parser, glyph rasterizer and (Wave 2) shaping. Text metrics drive layout, so golden diffs amplify font differences. | High | Text fixtures differ from goldens | W1-5 delivers `cmap`/`glyf`/metrics + a coverage rasterizer in Wave 1; goldens are captured on the *same Mac* with the same system font set; thresholds allow small anti-aliasing differences; shaping deferred to W2 | Accept; per-page diff numbers in the test log |
| R3 | HTML/CSS/layout fidelity long tail (adoption agency, foster parenting, margin collapse, line breaking, grid/table edge cases) | High | Some fixtures differ from upstream | Goldens pin 14 representative pages; `html5lib` subset; per-page MAE report makes drift visible; fix in follow-up commits per contract | Accept; iterate per fixture |
| R4 | C+ 0.4.0-alpha toolchain friction — `-I` only works before the source file and headers are resolved relative to the source root; `CPLUS_NULLABLE` / `CPLUS-NONNULL` analyzer requires null-returning pointers annotated; warnings promoted to errors unless `--no-werror`; compile time on 60k+ LOC | Medium | Stream build failures | Wave 0 verified the build recipe (`--no-werror --sanitize=none`, relative includes, nullable annotations); each module compiles as its own translation unit; streams build early with a smoke file | Verified in Wave 0 on `fc_base` |
| R5 | Upstream `v1.0.0` render pipeline bug — non-SVG pages go through `html::spec`, which drops `<body>` and renders blank (observed with the built binary). | Certain | Goldens would be blank white | Capture tool applies `tools/upstream-legacy-parser.patch` (restores the README-documented legacy parser path) and records `binary_patch` in the manifest; our port implements the full spec tokenizer/tree builder per Wave 1 anyway | Documented in manifest + plan |
| R6 | `fc_net` / PNG need OpenSSL, zlib, brotli system libraries (macOS + Linux) | Medium | Build friction on other machines | Wave 1 `build.sh` probes Homebrew prefixes like `apps/ccurl`; Wave 0 needs none of them | Fine |
| R7 | Golden images are platform-dependent (fonts, antialiasing) | Medium | Tests fail on Linux CI | Tests compare only committed PNGs; regeneration documented as macOS-only; a tolerance metric is used, not byte equality | Accepted |
| R8 | Performance — naive C+ implementation slower than released Rust | Medium | Benchmark table | Same arena/index data model as upstream; `--release` builds; measure early in W1; report honestly with faster/slower | Measure, don't guess |
| R9 | Scope creep (web APIs, WebGPU, media, DevTools, WPT) | Medium | Waves never finish | Waves are gated by acceptance criteria; stubs documented; Wave 3+ items explicitly deferred | Hold the line |
| R10 | Licence / notices — MIT upstream, plus fonts and data | Low | Legal hygiene | `apps/cplus-browser/NOTICE.md` copies upstream MIT text and notes the golden-capture patch | Done in Wave 0 |

---

## 7. Wave 1 acceptance criteria

1. `bash apps/cplus-browser/build.sh --release` succeeds on this Mac (no
   network); `apps/cplus-browser/dist/cplus-browser-macos-arm64` exists;
   `cplus-browser --version`/`--help` work and list the upstream option names.
2. `cplus-browser render fixtures/pages/<name>.html -o out.png` produces a
   valid 800-wide PNG (height ≥ 600, matching the golden) for all 14 fixtures without crashing; self-render is
   deterministic (same bytes on two consecutive runs).
3. Golden comparison against `fixtures/golden/*.png`: MAE ≤ 2.5% and ≥ 98%
   pixels within ±16/255 on the CSS fixtures (text-heavy fixtures reported
   separately); every fixture's dimensions match the golden exactly.
4. `cplus-browser render http://127.0.0.1:<port>/hello.html -o out.png`
   fetches, renders and matches the golden (loopback HTTP; plus redirect,
   gzip, 404 exit-code tests in `tests/cplus-browser/test_net.py`).
5. `--selftest` runs the Wave 1 module selftests (base, dom, html, css, style,
   layout, canvas, png, fonts, net) and passes; `--selftest --module <name>`
   selects one.
6. Ported HTML/CSS/DOM unit tests: ≥ 95% of the non-ignored upstream
   `#[test]` functions belonging to Wave 1 modules pass, mapped in
   `upstream_tests.json`.
7. `python3 -m pytest tests/cplus-browser` passes (≥ 40 cases, loopback only).
8. `python3 benchmarks/cplus-browser/bench.py` prints the table and
   `benchmarks/cplus-browser/results.md` records measured numbers for C+ and
   upstream Falco on this Mac, using faster/slower wording.
9. `apps/cplus-browser/README.md` documents what is ported (Wave 1 static
   renderer), what is not (JS, window, web APIs — Wave 2), build/run on
   macOS/Linux, the Windows notice, and has at least one screenshot in
   `docs/screenshots/cplus-browser/`.
10. No stubs in Wave 1 module sources: every Wave 1 header function has a
    real implementation or is listed under "Wave 1 limits" in the README.

---

## 8. Effort sizing

| Wave | Streams | Est. new C+ LOC | Est. wall-clock (parallel crew) |
| --- | ---: | ---: | --- |
| Wave 0 (this PR) | 1 | ~0.9k + 23 headers | done |
| Wave 1 — static renderer | 10 | ~55–70k | 2–4 days |
| Wave 2 — JS, window, forms, breadth | 9 | ~70–95k | multi-week |
| Wave 3+ (HTTP/2, WebGL, media, AVIF, WPT) | — | deferred | — |
| **Total** | | **~130–165k** | |

Honest summary: the static renderer (Wave 1) is a realistic, high-value
showcase deliverable; the JS engine (Wave 2) is the dominant risk and a real
port deserves its own wave.

---

## 9. References

- Upstream: `README.md`, `Cargo.toml`, `src/main.rs`, `src/lib.rs`,
  `src/*/mod.rs`, `.github/workflows/ci.yml`, `docs/falco.svg`.
- Pin: commit `f0b4028` (tag `v1.0.0`), `github.com/poxk/Falco`, MIT.
- Local clone and build: `~/.capy/work/falco-upstream` (built with
  `cargo build --release --no-default-features --features "tls,real-tls"` to
  avoid the `openh264` download; binary `target/release/falco`, 6.6 MiB).
- Goldens: `tests/cplus-browser/fixtures/golden/manifest.json`,
  `tests/cplus-browser/tools/capture_goldens.py`,
  `tests/cplus-browser/tools/upstream-legacy-parser.patch`.
- Showcase conventions: `docs/CONVENTIONS.md`,
  `~/.capy/drive/captain-c-plus-apps/CREW.md`,
  `docs/plans/blood-browser-port.md` (house style for this plan).
