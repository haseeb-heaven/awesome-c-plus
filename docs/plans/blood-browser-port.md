# Blood Browser → Modern C+ port plan

Status: **plan only** (no code in this PR).
Target repo: `haseeb-heaven/awesome-c-plus`, branch `plan/blood-browser-port`.
Upstream: <https://github.com/context-dot-dev/blood-browser> (MIT), pinned at
`7930f96` ("Merge pull request #126 from context-dot-dev/docs/conformance-29e1a69"),
release tag `v0.1.1` (25 Dec 2026), measured on 26 Dec 2026 from a local clone at
`~/.capy/work/blood-browser-upstream`.

> Blood Browser is a whole browser written from scratch in the Blood language
> (~352k lines of Blood): HTML tokenizer + tree builder, CSS parser + cascade +
> computed values, layout (block/inline/flex/grid/table/positioned), software
> paint + raster, fonts (sfnt/CFF/GSUB/GPOS, bidi, UAX #14), a from-scratch
> ECMAScript engine (~46k lines, 99.39% of test262), a web-platform layer
> (~138k lines), an HTTP/TLS I/O layer, extractors (text/links/metadata/
> markdown/tables/spec-driven), a PDF printer, an HTTP service, CDP/WebDriver/
> BiDi servers, an MCP server and an embedded LLM agent.

This document is the inventory and the wave plan for porting it to Modern C+
(`c+` v0.3.3-alpha) as one new showcase project, `apps/bloodbrowser`.

---

## 1. Upstream inventory at a glance

| Measure | Value |
| --- | ---: |
| `.blood` source files | 1,623 |
| Lines of Blood (all `.blood`) | 351,970 |
| Bytes of Blood source | 20,481,588 (20.5 MB) |
| Packages under `pkg/` | 21 (20 named by the brief + `webgl`) |
| `pkg/` files / LOC | 1,566 / 348,905 |
| In-source unit tests (`*_tests.blood` inside `pkg/`) | 593 files / 41,586 LOC, run by `blood test` |
| `tests/` (conformance + e2e runners) | 43 `.blood` (2,287 LOC) + 596 JS/Python/JSON runner files across ~40 suites |
| `bench/` | 7 `.blood` (357 LOC) + 263 JS/Python harness files |
| `apps/web/` | 173 files, Next.js documentation site — **not** part of the browser |
| `tools/` | 10 `.blood` dev tools |
| Release binary (macOS arm64, `v0.1.1`) | `blood-browser-macos-arm64.gz` — available to us for goldens and benchmarks |

External Blood-stdlib packages the browser imports (`package.lock`, Blood
0.0.21): `image` (PNG/JPEG/GIF/WebP codecs), `color`, `brotli`, `xml`,
`regex`, `http`, `tls`, `tls.io`, `schedule`; `md` and `ansi` are test-only.

### 1.1 Module inventory (per `pkg/`)

"Port class": **now** = Wave 1, **later** = Wave 2–4, **skip** = do not port
(replace with a system library or drop).

| Module | Files | LOC | Bytes | Role | Depends on (Blood) | Port class & note |
| --- | ---: | ---: | ---: | --- | --- | --- |
| `base` | 4 | 658 | 33,746 | Shared value types: `NodeId`, `Rect`, `Size`, `Color`, `Affine`, interned names; no deps. | — | **now** — write first; every other module imports it (`bb_base.hp`). |
| `dom` | 8 | 1,148 | 47,112 | Document tree as an arena of nodes addressed by `u32`; tree surgery, attributes, serialization helpers, mutation records, mailcap/srcset helpers. | `base` | **now** — small, and every downstream module needs its header. |
| `html` | 29 | 7,312 | 632,786 | Byte-stream encoding sniff/detect/decode (all WHATWG encodings, big tables), tokenizer, tree construction (all insertion modes, adoption agency, foreign content), fragment parsing, serializer, XML. | `base`, `dom`, `xml` | **now** — self-contained; validated by html5lib-tests. |
| `css` | 134 | 27,221 | 1,261,677 | Tokenizer, parser, selector engine (incl. `:has`, `:is`), media queries, UA stylesheet, cascade, computed values, incremental restyle/splice hooks. | `base`, `dom` | **now** — largest non-JS module; split parser/selector vs cascade/computed between streams. |
| `layout` | 121 | 24,749 | 3,215,523 | Boxes from styled nodes: block, inline, line breaking, flex, grid, table, positioned, floats, counters, damage/partial relayout. | `base`, `dom`, `css`, `fonts`, `raster`, `unorm` | **now (subset) / later** — Wave 1 covers block, inline, basic flex, positioned, replaced boxes; grid, table, floats, counters in Wave 2. |
| `paint` | 97 | 12,254 | 546,669 | Paint tree, stacking contexts, backgrounds, borders, `border-image`, gradients, shadows, transforms, filters/layers, text runs, image decode glue, output encoders. | `base`, `dom`, `css`, `raster`, `fonts`, `layout` | **now** — Wave 1 paints backgrounds, borders, text, images, stacking. |
| `raster` | 33 | 5,664 | 216,124 | Software rasterizer: canvas, paths, fill/stroke, anti-aliasing, clipping, masks, blends, layers, blurs/filters, noise, SVG paths, image resampling, half-float. | `base` | **now** — self-contained; highest-risk-free stream; golden PNGs. |
| `fonts` | 65 | 13,206 | 997,762 | Font DB and matching, sfnt/TTC/dfont/CFF/bitmap/color parsing, `cmap`/`glyf` outlines, OTL `GSUB`/`GPOS`, bidi (UAX #9), line breaks (UAX #14), fallback, web fonts. | `base`, `raster`, `brotli` | **now (metrics + glyf outlines + system font lookup), later (shaping/bidi)** — Wave 1 renders system SF/TTF text; GSUB/GPOS and bidi in Wave 2. |
| `extract` | 23 | 5,577 | 233,578 | Markdown, plain text, links, metadata, tables, JSON-spec selection, readability/main-content. | `base`, `dom`, `css`, `layout`, `html`, `regex` | **now** — high user value, no JS or paint needed ($html/text/links/json$ surface). |
| `unorm` | 7 | 454 | 226,273 | Unicode normalization (NFC/NFD/NFKC/NFKD) tables + properties. | — | **now (mechanical)** — tables generated from Unicode data; shipped with notices. |
| `uniconf` | 6 | 394 | 15,532 | Unicode conformance runner. | `unorm` | **skip** — dev harness. |
| `net` | 15 | 1,221 | 50,309 | Capability-free wire protocol between page and I/O thread (`net.Handle`, requests, events, cookies model, proxy rules, interception, offline). | `base` | **later** — only needed once there are separate page processes / JS requests; Wave 1 calls the HTTP client directly. |
| `netio` | 41 | 7,104 | 425,818 | I/O thread: sockets, TLS, HTTP/1.1 + HTTP/2, DNS, proxies, cookie jar, cache, CORS, content decoding (gzip/deflate/brotli), PSL. | `net`, `base`, `http`, `tls`, `tls12`, `brotli` | **now (HTTP/1.1 + cookies + redirects + gzip/deflate/brotli over OpenSSL/zlib)**, later (H2, cache, proxy, CORS) — replace Blood stdlib `http`/`tls` with OpenSSL, as `apps/ccurl` already links `-lssl -lcrypto -lz`. |
| `tls12` | 16 | 3,267 | 171,305 | Own TLS 1.2/1.3 stack (upstream reimplemented TLS because Blood has none). | `base` | **skip** — OpenSSL covers macOS and Linux in this showcase. |
| `print` | 18 | 1,729 | 72,949 | PDF writer: pages, margins, paper sizes, column fragmentation, font embedding, navigation. | `base`, `layout`, `fonts`, `paint`, `raster` | **later** — Wave 2 (`pdf` command). |
| `webcrypto` | 24 | 6,936 | 311,130 | SubtleCrypto: SHA-2, AES-GCM/CBC, RSA (keys, generate, sign), ECDSA P-256/P-521, HKDF, DER. | `base` | **later** — only reachable from script; can delegate to OpenSSL when JS lands. |
| `avif` | 31 | 9,244 | 616,988 | AVIF still-image decoder (AV1 intra). | `image`, `color` | **skip / later** — huge, and not needed for PNG/JPEG screenshots. |
| `webgl` | 26 | 6,645 | 283,331 | WebGL 1/2 subset: GLSL preprocessor/compiler, VM, rasterizer over `raster`. | `base`, `raster`, `webcrypto` | **later** — only reachable from script; Wave 4 at the earliest. |
| `engine` | 682 | 183,998 | 9,442,048 | The browser engine. `engine/js` (186 files, 46,403 LOC): values, lexer, parser, bytecode, interpreter, heap/GC, objects/shapes, builtins, RegExp, Intl, Temporal, promises, async. `engine/web` (495 files, 137,579 LOC): DOM wrappers and mutation, events, HTML/CSSOM/Geometry/Storage/Fetch/Canvas/Animation/Window bindings, workers, WebAssembly, streaming parsers, JS-scripted page host. | `base`, `dom`, `html`, `css`, `fonts`, `raster`, `layout`, `paint`, `net`, `unorm`, `webcrypto`, `webgl`, `brotli`, `image` | **later — the single biggest risk.** See §7. Wave 3 ports a scraping-grade JS subset + DOM bindings; test262-grade parity is explicitly out of scope for this showcase. |
| `fontcheck` | 3 | 148 | 6,154 | Dev tool for fonts. | `fonts`, `raster` | **skip** — dev tool. |
| `app` | 179 | 29,976 | 1,543,560 | The program: `cli.blood` (285 LOC — the whole CLI is one file), `job`/`render` (26 files: fetch → parse → style → layout → paint → emit), `serve` REST + worker pool, `cdp` (43), `bidi` (17), `webdriver` (9), `mcp` (2), `agent` (12, embedded LLM driver), `control` (25), `pool`, `api`, `doctor`. | all of the above | **now (`cli` + `job`/`render` subset), later (`serve`, `mcp`), skip for now (`cdp`/`bidi`/`webdriver`/`agent`)** — all of those need JS `eval`/DOM wrappers, i.e. Wave 3+. |

`pkg/` total: **1,566 files, 348,905 LOC** (of which 593 files / 41,586 LOC are
in-source tests), plus `tests/` (43 `.blood`, 2,287 LOC + big JS/Python
harnesses), `bench/` (7 `.blood`, 357 LOC + 263 harness files), `tools/`.

---

## 2. What the browser actually does (tests, bench, CLI)

### 2.1 Tests — what upstream measures

In-source `*_tests.blood` (593 files, `blood test`) cover every package:
tokenizer/modes, selector matching, cascade, raster coverage, font tables,
network, etc. `tests/` holds conformance + e2e:

| Suite (dir) | What it proves |
| --- | --- |
| `tests/smoke` (`smoke.mjs`, `depth.mjs`) | CLI contract end-to-end: `html`, `text`, `links`, `extract --spec`, `tables --format csv`, `markdown --main-only`, `text --selector`, screenshot dims, `--html` literal, JS-on cases (`eval`, timers, `networkidle`), `agent --no-llm`, `run FILE.js`; native recursion depth limits. |
| `tests/html5lib` + `tests/corpus` | HTML tokenizer and tree-construction conformance, golden DOMs. |
| `tests/layout`, `tests/boxes`, `tests/paint`, `tests/raster`, `tests/relayout`, `tests/stylespeed`, `tests/cssom` | Box geometry, paint order, raster output, incremental restyle/layout, CSSOM. |
| `tests/net`, `tests/fetchapi`, `tests/service` | Network behaviour, cookies, CORS, cache, service workers, worker warm pool. |
| `tests/page`, `tests/sites`, `tests/suites`, `tests/usecases`, `tests/interactive`, `tests/lab`, `tests/apps` | Page comparisons against Chrome, framework apps, interaction flows. |
| `tests/jsnum`, `tests/regexp`, `tests/test262` | JS numeric semantics, RegExp, full test262 (103,338/103,970 = 99.39% upstream). |
| `tests/cdp`, `tests/webdriver`, `tests/mcp`, `tests/agent` | CDP/WebDriver/BiDi/MCP/agent protocol suites (Playwright 96.9–99.8%, Puppeteer 97.8%, Selenium 97.5–97.8%, WPT WebDriver classic 98.1% / BiDi 99.6% upstream, all vs Chrome 151). |
| `tests/wasm`, `tests/webgl`, `tests/canvas`, `tests/dawn`, `tests/platform`, `tests/robust` | JS-side subsystems and crash robustness. |

Upstream conformance summary (`docs/CONFORMANCE.md`, 26 Dec 2026): WPT
testharness 15,399/21,686 (71.0%), WPT reftests 18,239/27,375 (66.6%), WPT
crash 100%, test262 99.39%.

### 2.2 Benchmarks — what upstream measures

| Harness | Measures | Upstream numbers (Linux EPYC, `docs/BENCHMARKS.md`) |
| --- | --- | --- |
| `bench/demo.sh` (Lightpanda demo, 933 local pages, Puppeteer script 100 runs) | Crawl wall time, CPU time, peak PSS memory; launch-to-script latency | 933-page crawl 3.77 s / 1.27 s CPU / 27.9 MiB PSS vs Chromium 14.49 s / 21.18 s / 964 MiB; Puppeteer 100 runs 0.58 s vs 4.42 s |
| `bench/final.sh` / `bench/run.sh` | Start-to-picture, pictures/sec, markdown/sec, CDP/WebDriver latency, size on disk | 20 ms to screenshot vs 144 ms; 501 screenshots/s vs 55; 26.4 MB binary |
| `bench/pages.mjs` | 240 real recorded pages offline: pages/s, CPU/page, memory, HTML and Markdown | Markdown 22.9 p/s (scripts on) / 334 (off) vs Chromium 10.7 / 35.7 |
| `bench/js` | JS engine kernels vs Node 24 (jitless and default), cold eval | per-kernel ratios |
| `bench/memory` | Load/raster memory, warm-vs-cold, digests | CSV + stress scripts |
| `bench/launch`, `bench/automation`, `bench/webdriver`, `bench/markdown` | Startup, automation, protocol overhead, Markdown throughput | — |

### 2.3 Public CLI surface (from `pkg/app/cli.blood` + `api.blood::what_of`)

```
blood-browser COMMAND [OPTIONS] URL ...
```

| Command | Output | Notes |
| --- | --- | --- |
| `html` | serialized DOM after load | the "get HTML" command |
| `text` | plain text | `--selector` limits scope |
| `links` | JSON array of `{url, …}` | `--selector` |
| `metadata` | JSON | title, meta, canonical, etc. |
| `markdown` | Markdown | `--main-only`, `--no-links`, `--no-images`, `--prefer-markdown` |
| `extract` | JSON per `--spec` | selector-driven field extraction, types (text/number/attr/list) |
| `tables` | JSON or CSV (`--format`) | |
| `screenshot` | PNG/JPEG (`-o`, `--format`, `--quality`, `--full-page`, `--transparent`, `--selector`, `--viewport WxH`, `--width/--height`, `--scale`, `--animations`) | |
| `pdf` | PDF (`--paper`, `--margin`, `--page-ranges`, `--landscape`, `--print-background`, `--header-footer`) | |
| `eval` | JSON of `--script` result | needs JS (Wave 3) |
| `render` | multiple outputs as JSON (`--outputs screenshot,markdown,html,text,data`) | multi-URL batch, `{n}` output template |
| `serve` | HTTP API on 127.0.0.1:9222 (`/health`, `/metrics`, `POST /v1/{html,text,links,metadata,markdown,extract,evaluate,screenshot,pdf}`), `--cdp`, `--webdriver`, `--mcp` | worker pool |
| `mcp` | MCP over stdio | needs JS for most tools |
| `agent` | one-shot or interactive browser driving a model | Wave 4 |
| `run FILE.js` | executes a saved page script without a model | Wave 3+ |
| `doctor` | host capability checks | |
| `version`, `help`, `reference` | text / JSON | |

Cross-cutting options (names to mirror exactly in C+): `-o/--output` (`-` or
`{n}`), `--sync`, `-j/--concurrency` (1..64), `--html` (literal HTML),
`--viewport`, `--width`, `--height`, `--scale`, `--paper`, `--margin`,
`--page-ranges`, `--landscape`, `--print-background`, `--header-footer`,
`--full-page`, `--selector`, `--format`, `--fixed-font`, `--text-aa`,
`--quality`, `--transparent`, `--animations`, `--no-links`, `--no-images`,
`--prefer-markdown`, `--main-only`, `--wait-until` (settled|load|domcontentloaded|networkidle0|networkidle2),
`--wait-for`, `--wait-function`, `--delay-ms`, `--advance-ms`, `--settle-ms`,
`--timeout` (alias `--timeout-ms`), `-H/--header`, `-b/--cookie`,
`--cookie-file`, `-A/--user-agent`, `--language`, `--proxy`, `--no-proxy`,
`--insecure`, `--no-javascript` (alias `--no-js`), `--dark`, `--block`,
`--script`, `--spec`, `--actions` (click/type/press/select/hover/scroll/wait-for/delay/evaluate),
`--outputs`, `--cookie-jar`, `--clock-ms`, `--seed`, `--json`, `--timings`.
Exit codes: 0 ok, 2 usage, 3 I/O, 4 load/policy, 5 timeout, 6 render/worker.
A bare `URL` defaults to `https://` (`http://` for localhost).

### 2.4 Must-have commands for a first working port (Wave 1)

`html`, `text`, `links`, `metadata`, `markdown`, `extract --spec`,
`tables`, `screenshot` (PNG + JPEG, `--viewport`, `--full-page`,
`--selector`, `--html`, `-o`), `version`, `help`, `doctor`; `--json`
envelope, `--timings`, multi-URL `{n}` batching; plain HTTP/HTTPS fetch with
redirects, gzip/deflate/brotli, `-H -A -b --cookie-file --insecure --timeout`.
`--no-javascript` accepted (no-op). No `eval`, `actions`, `pdf`, `serve`,
`mcp`, `agent` in Wave 1 — they follow in Waves 2–4.

That set is exactly the scraping core README advertises (`html`, `text`,
`links`, `markdown`, `extract`, `screenshot`), minus script execution.

---

## 3. Target architecture in awesome-c-plus

### 3.1 Project name and layout

```
apps/bloodbrowser/                     (project "bloodbrowser"; binary "bloodbrowser")
  build.sh  build.ps1  run.sh  README.md
  src/
    main.cp                            entry point + command dispatch
    include/                           shared .hp headers, one per module (the contract)
      bb_base.hp  bb_dom.hp  bb_html.hp  bb_css.hp  bb_layout.hp
      bb_paint.hp bb_raster.hp bb_fonts.hp bb_extract.hp bb_net.hp bb_cli.hp
      bb_js.hp  bb_print.hp            (later waves)
    base/bb_base.cp
    raster/bb_raster.cp  bb_raster_path.cp  bb_raster_fill.cp  bb_raster_stroke.cp
           bb_raster_blend.cp  bb_raster_image.cp  bb_raster_encode.cp
    dom/bb_dom.cp
    html/bb_html_token.cp  bb_html_tree.cp  bb_html_enc.cp  bb_html_entity.cp
         bb_html_serial.cp  bb_html_charref.cp
    css/bb_css_token.cp  bb_css_parse.cp  bb_css_selector.cp  bb_css_media.cp
        bb_css_cascade.cp  bb_css_values.cp  bb_css_ua.cp
    fonts/bb_font_sfnt.cp  bb_font_cmap.cp  bb_font_glyf.cp  bb_font_metrics.cp
          bb_font_db.cp  bb_font_bidi.cp  bb_font_break.cp  bb_font_shape.cp
    layout/bb_layout_box.cp  bb_layout_block.cp  bb_layout_inline.cp
           bb_layout_flex.cp  bb_layout_pos.cp  bb_layout_grid.cp  bb_layout_table.cp
    paint/bb_paint_tree.cp  bb_paint_bg.cp  bb_paint_border.cp  bb_paint_text.cp
          bb_paint_image.cp  bb_paint_stack.cp  bb_paint_shadow.cp
    extract/bb_extract_text.cp  bb_extract_links.cp  bb_extract_meta.cp
            bb_extract_md.cp  bb_extract_table.cp  bb_extract_select.cp
    net/bb_net_http.cp  bb_net_cookie.cp  bb_net_url.cp  bb_net_decode.cp
    cli/bb_cli_parse.cp  bb_cli_job.cp  bb_cli_emit.cp  bb_cli_batch.cp
    js/  web/  print/  service/        later waves (own subdirs, own headers)
  shims/                               tiny .c/.h shims only where the OS needs them:
      bb_image_shim.c                  stb_image_write (PNG/JPEG encoder) — vendored from cplus-sdk/third_party/stb
      bb_sysfonts_shim.c               macOS CoreText font enumeration (Linux: fontconfig-free dir scan)
  samples/                             fixtures referenced by README
  bin/                                 built binary (git-ignored)
  dist/bloodbrowser-macos-arm64        release binary (committed)
tests/bloodbrowser/                    pytest e2e, zero external network
benchmarks/bloodbrowser/bench.py + results.md
docs/screenshots/bloodbrowser/
```

Naming decision: **`apps/bloodbrowser`** (binary `bloodbrowser`), not
`cbrowser-ng` — `apps/cbrowser` already exists as the AppKit + WKWebView GUI
browser, and sharing the `cbrowser` prefix would confuse both. Build via
`scripts/build-all.sh bloodbrowser`; `scripts/test-all.sh` picks up
`tests/bloodbrowser`; `scripts/bench-all.sh` picks up `benchmarks/bloodbrowser`.

### 3.2 Module boundaries and shared headers

- Every module's public surface lives in exactly one header under `src/include/`
  (`bb_<module>.hp`). Headers are **written in Wave 0 and frozen**; a stream
  that needs a header change asks the integration owner (single-writer rule,
  §4).
- Same data model as upstream — **arenas and indexes, not pointers**:
  `uint32_t` node ids into flat vectors (`uint32_t` boxes, styles, runs), so
  the port stays compact, cheap to drop, and impossible to corrupt through a bad
  index. Interned strings (`uint32_t`) for tag/attr/prop names.
- Ownership: C+ classes with explicit `drop`; no raw `new`/`delete` in module
  code except in the shims; arenas are `Vector<T>` wrapped in a struct.
- **Capability discipline** replaces Blood's effect system: `net` is the only
  module allowed to touch sockets/files (behind `bb_net_http.hp`); the
  parse/style/layout/paint stack never takes an fd or path. When JS lands
  (Wave 3) the same split is enforced by the `web` layer calling only
  `bb_net_*` — a page can never open a file or a socket directly.
- **Process model**: Wave 1–2 is one process, one page at a time (plus
  `-j N` threads/forks for multi-URL batches). Wave 2's `serve` adds the
  worker-pool shape (one worker per page, kill on timeout) once `fork`/pipe
  plumbing is needed.
- **Build**: `c+ build src/main.cp <module .cp files…> --release -I src/include [-I src]
  -o bin/bloodbrowser -lssl -lcrypto -lz -lbrotli` plus the two `.c` shims
  compiled by `clang` in `build.sh` and linked. `build.ps1` prints a clear
  unsupported notice (OpenSSL/`c+.exe` unavailable on Windows, same as
  `apps/ccurl`). System dependencies on macOS: Homebrew `openssl@3`, `zlib`,
  `brotli`; on Linux: `libssl-dev zlib1g-dev libbrotli-dev`.

### 3.3 Library substitution map (Blood stdlib → C+)

| Upstream stdlib | Replacement |
| --- | --- |
| `image` (PNG/JPEG encode/decode) | `stb_image_write.h`/`stb_image.h` from `cplus-sdk/third_party/stb` via `shims/bb_image_shim.c` for Wave 1; own encoder in `raster` later if needed. |
| `color` | `bb_base.hp` `BColor` (sRGB/premul f32) — no external need. |
| `brotli` | system `libbrotli` (`-lbrotlidec`) for `Content-Encoding: br`. |
| `http`, `tls`, `tls.io` | own HTTP/1.1 client in `src/net` over POSIX sockets + OpenSSL (same shape as `apps/ccurl`), `libz` (`-lz`). No libcurl. |
| `regex` | small byte/regex engine in `extract` (only used by `extract` selection); Wave 1 needs literals + classes only. |
| `xml` | fragment of `html` (XML serializer already in `html`). |
| `md`, `ansi` | test-only, not needed. |

---

## 4. Phased plan: waves, parallel workstreams, file ownership

Rules for every wave:

1. **One owner per path.** A stream may only create/edit files inside the
   paths it owns; it never edits another stream's files.
2. Shared headers (`src/include/bb_*.hp`) and `src/main.cp`, `build.sh`,
   `build.ps1` are owned by the **integration owner** (the thread that opens
   the wave's PR). Streams request header additions in their report; the
   integration owner lands them in the wave's first commit before the streams
   branch, so streams build against a frozen contract.
3. Each stream delivers: module source, in-module `selftest` reachable from
   `bb <module> --selftest` (optional), its slice of `tests/bloodbrowser/`,
   and a short note in its PR body.
4. A stream must leave the tree building (`apps/bloodbrowser/build.sh --debug`
   green) when it merges.

### Wave 0 — scaffold and contracts (1 thread, ~1 day)

Owner: integration thread.
Deliverables: `apps/bloodbrowser/{build.sh,build.ps1,run.sh,README.md,src/main.cp}`,
all `src/include/bb_*.hp` headers, `src/base/bb_base.cp`, `shims/`, and the
golden-capture tool (`tests/bloodbrowser/tools/capture_goldens.py` using the
upstream `blood-browser-macos-arm64` release binary) that writes
`tests/bloodbrowser/fixtures/golden/` with a manifest pinning upstream
`v0.1.1` + commit `7930f96`.
Exit: `scripts/build-all.sh bloodbrowser` builds the stub; `bloodbrowser
version` prints a version; goldens committed.

### Wave 1 — static renderer + scraping core (9 parallel streams)

Goal: the §2.4 command set, fetched over HTTP(S), rendered by our own
HTML → DOM → CSS → layout → paint → raster → PNG/JPEG pipeline, no JS.

| Stream | Owns (files) | Depends on | Delivers |
| --- | --- | --- | --- |
| **W1-1 base+raster** | `src/base/`, `src/raster/`, `shims/bb_image_shim.c` | headers | Canvas, paths, fills, strokes, clip, masks, blends, layers, blurs, image resample, PNG/JPEG encode |
| **W1-2 dom+html** | `src/dom/`, `src/html/` | W1-1 ids | Encoding sniff/decode, tokenizer, tree construction, entities, serializer, fragment parse, `dom` tree + query helpers |
| **W1-3 css-parse** | `src/css/bb_css_token.cp`, `bb_css_parse.cp`, `bb_css_selector.cp`, `bb_css_media.cp`, `bb_css_ua.cp` | W1-2 dom header | Parser, selector matching (`:is/:where/:not/:has`, `:nth-*`), media queries, UA sheet |
| **W1-4 css-cascade** | `src/css/bb_css_cascade.cp`, `bb_css_values.cp` | W1-3 | Cascade, specificity, inheritance, computed values, `getComputedStyle`-equivalent text |
| **W1-5 fonts** | `src/fonts/`, `shims/bb_sysfonts_shim.c` | headers | System font DB, sfnt/TTC parse, `cmap`, `glyf` outlines, metrics, kerning; bidi/linebreak tables (`unorm` data under `src/fonts/bb_unorm_data.cp`) |
| **W1-6 layout** | `src/layout/` (Wave 1 files: `box`, `block`, `inline`, `flex`, `pos`) | W1-4, W1-5 | Block flow, inline formatting, line breaking, basic flex, positioned, replaced boxes, `--viewport` sizing, `--full-page` height computation |
| **W1-7 paint** | `src/paint/` | W1-6, W1-1 | Stacking contexts, backgrounds, borders, text runs, images, shadows/clip basics, paint → `raster.Canvas` |
| **W1-8 extract** | `src/extract/` | W1-2, W1-4 selector API | `text`, `links`, `metadata`, `markdown`, `tables`, `select --spec`, `--selector` scoping |
| **W1-9 net+cli** | `src/net/`, `src/cli/`, `src/main.cp` | headers | HTTP/1.1 GET/POST over OpenSSL, redirects, cookies (`-b`, `--cookie-file`, `--cookie-jar`), headers/UA/language, gzip/deflate/br, `--insecure`, `--timeout`; option grammar + batch + `{n}` + `--json` + `--timings` + exit codes; `html/text/links/metadata/markdown/extract/tables/screenshot/doctor/version/help` dispatch |

Wave 1 is sized ~90–100k lines of C+ (dom/html 8k, css 27k, fonts 13k subset ~8k,
layout 12k, paint 12k, raster 6k, extract 6k, net 4k, cli 2k, base 0.5k,
tables/generated). With 9 streams in parallel it is roughly 2–4 days of wall
clock for a full crew; the critical path is css → layout → paint → screenshot.

**Wave 1 definition of done is §8.**

### Wave 2 — fidelity, PDF, service, crawl (8–10 streams)

| Stream | Owns | Delivers |
| --- | --- | --- |
| W2-1 layout long tail | `src/layout/bb_layout_grid.cp`, `bb_layout_table.cp`, `bb_layout_float.cp`, `bb_layout_counter.cp` | Grid, table layout, floats, counters, `border-collapse`, fragmentation |
| W2-2 paint/CSS long tail | `src/paint/` (extra files), `src/css/bb_css_splice.cp` | Gradients, transforms, filters, `border-image`, animations snapshot (`--animations finish|freeze|run`), incremental restyle |
| W2-3 shaping | `src/fonts/bb_font_shape.cp`, `bb_font_gsub.cp`, `bb_font_gpos.cp` | GSUB/GPOS, bidi, UAX #14 line breaks, `@font-face` web fonts, fallback, color glyphs |
| W2-4 print | `src/print/` | `pdf` command: pages, margins, paper sizes, page ranges, header/footer, font embedding |
| W2-5 service | `src/service/` | `serve` REST (`/health`, `/metrics`, `/v1/*`), worker pool with `fork`/pipe, timeout kill, concurrency queue |
| W2-6 actions/dark/media | `src/cli/bb_cli_actions.cp` (read-only owned file), `src/dom` action hooks | `--actions` click/type/hover/scroll/select/delay on static DOM; `--dark` (`prefers-color-scheme`), `--block` |
| W2-7 crawl/cache/net | `src/net/` (extra files) | `-j` concurrency, cache, proxy, HTTP/2, `--sync` |
| W2-8 extract polish | `src/extract/` | `--main-only` readability parity, `--no-links/--no-images`, `--prefer-markdown` |
| Integration owner | `src/main.cp`, headers | wires streams, golden refresh |

### Wave 3 — JavaScript (the big one; 12–18 streams, multi-week)

Scope: enough ECMAScript + DOM to run scraping pages, **not** test262 parity.
Streams (each owns `src/js/*` or `src/web/*` files):

- JS core: values (NaN-boxed 64-bit), lexer, parser (AST), bytecode compiler,
  register VM, shapes/slots objects, arrays, strings (rope/latin1/utf16),
  GC (mark-sweep over arenas), builtins (Object/Array/String/Number/Math/JSON/
  Date/Errors), RegExp engine, Promise/microtasks, async/generators, Map/Set,
  TypedArrays, `eval`/`Function`, modules.
- Web bindings subset: `window`, `document` (DOM wrappers, `querySelector*`,
  `innerHTML`, `createElement`, attributes, events, `MutationObserver`),
  timers, `fetch`/`XHR`, `localStorage`, `history`, `Location`, `performance`.
- Then: `eval`, `--wait-for`, `--wait-function`, `--wait-until`, `run FILE.js`.
- Gate: selected test262 subset (built-ins that are implemented) ≥ 95%,
  upstream `tests/jsnum` + `tests/regexp` behaviour, the upstream `smoke.mjs --js`
  checks.

### Wave 4 — protocols and platform (15+ streams)

`cdp` (43 files upstream), `bidi`, `webdriver`, `mcp`, `agent`, `webgl`,
`webcrypto` (OpenSSL-backed), WebAssembly, workers, CSSOM/animations APIs,
`avif`, full test262/WPT parity. Each of these is its own decision once
Waves 1–3 land.

---

## 5. Test plan

All tests live in `tests/bloodbrowser/` (pytest/unittest, **zero external
network**; a loopback `http.server` fixture is started in-process, as upstream
`tests/smoke/smoke.mjs` does).

1. **Golden corpus** — 12–16 fixture pages under `fixtures/pages/` (simple
   article, tables, forms, floats/flex/grid, nested lists, inline styles,
   external+inline CSS, `<img>` PNG/JPEG, entities/charrefs, unicode/RTL,
   malformed HTML, huge page) plus 6 real-world-shaped saved pages (static
   snapshots of public docs pages). Goldens captured once with the upstream
   `blood-browser-macos-arm64` v0.1.1 release binary (`capture_goldens.py`),
   stored under `fixtures/golden/<page>/{dom.html,text.txt,links.json,meta.json,md.md,shot.png}`
   with a manifest recording the upstream sha and command lines.
2. **CLI contract tests** — port `tests/smoke/smoke.mjs` checks to Python:
   every command, `--html`, `--selector`, `--format`, `--json` envelope keys,
   `--timings`, `{n}` multi-URL, exit codes (usage 2, I/O 3, load 4, timeout 5),
   `-o -` stdout, `--viewport` geometry, `full-page` height.
3. **HTML conformance** — vendor a pinned subset of `html5lib-tests`
   tree-construction and tokenizer cases (JSON, fetched by a
   `tools/fetch-suites.sh` script, never committed) and run them against
   `bb_html_parse` via a tiny `bloodbrowser selftest --html5lib <dir>` hook.
   Gate: ≥ 95% tree-construction cases in Wave 1.
4. **DOM/CSS/layout/raster unit checks** — port the behaviours of upstream's
   in-source `*_tests.blood` into a table-driven `selftest` invoked from
   pytest (`bloodbrowser selftest --unit`), mirroring upstream file names so a
   reviewer can diff coverage.
5. **Screenshot comparison** — per golden page: exact-size check, then
   pixel comparison with a documented metric (mean absolute error over RGB and
   the fraction of pixels within ±16/255). Thresholds: ≥ 99% within tolerance
   and MAE ≤ 1.5% for CSS fixtures in Wave 1; report per-page numbers. Also
   capture a headless-Chrome reference via CDP
   (`/Applications/Google Chrome.app/Contents/MacOS/Google Chrome --headless --screenshot --window-size=W,H`)
   for the page-level cross-check; Chrome diffs are informational (layout
   engines differ) and recorded in the test report, not used as a hard gate
   except where upstream itself matched Chrome (content boxes, text).
6. **Determinism** — every test uses `--clock-ms` and `--seed` (and fixtures
   with no animation), so goldens are stable.
7. **Regression suite for the network layer** — `tests/bloodbrowser/test_net.py`:
   loopback server for redirects, chunked encoding, gzip/deflate/br, cookies,
   timeouts, 404/500, large bodies, header echo, `--insecure` against a
   self-signed loopback TLS server (Python `ssl`).
8. **CI shape** — `scripts/test-all.sh` runs `python3 -m pytest tests/bloodbrowser`
   after `build.sh`; no network.

## 6. Benchmark plan

`benchmarks/bloodbrowser/bench.py` (prints a table; results archived in
`benchmarks/bloodbrowser/results.md` with this machine's specs), three
baselines measured side by side on the same Mac:

- `bloodbrowser` (ours, `--release`)
- upstream `blood-browser` v0.1.1 macOS arm64 (released binary — the fidelity
  and speed reference)
- headless Chrome 151 (`--headless`, via CDP) where it applies

| Benchmark | Method | Metrics |
| --- | --- | --- |
| 933-page crawl, one at a time | Local mirror of the Lightpanda demo pages (static HTML fixtures), sequential crawl; `wait4` rusage | wall s, CPU s, peak RSS (MB) |
| Start-to-picture, small page | `screenshot --html fixture` repeated ×20; median | ms, RSS |
| Screenshot throughput | 32 small pages in one process / `-j` | pictures/s |
| HTML parse throughput | 240-shape local page set, parse-only (`--selftest --parse-only`) | pages/s, MB/s |
| Raster throughput | tile fills, strokes, blurs, image resample on a 1024² canvas | MPix/s |
| Text extraction / Markdown | same local set | pages/s |
| Binary size | `ls -lh dist/...` | MB |
| Memory for a heavy page | 2 MB HTML with 20k nodes, `wait4` peak RSS | MB |

Comparison wording follows CREW.md: the C+ port is described as **slower** or
**faster**, never "loses". Upstream's own published numbers (Linux EPYC) are
quoted only as context, since they were not measured on this Mac.

## 7. Risk register

| # | Risk | Likelihood | Impact | Mitigation | Call |
| --- | --- | --- | --- | --- | --- |
| R1 | **The JS engine + web platform** (`engine`: 184k LOC; 99.39% test262, 71% WPT testharness, 66.6% reftests upstream). This is a multi-engineer-year artifact in Blood's effect-typed style. | Certain | Blocks `eval`, `actions` with scripts, `serve`/CDP/WebDriver, most real-world sites | Ship the static browser first (Waves 1–2) — it is genuinely useful for scraping (`--no-javascript` is an upstream flag); scope Wave 3 to a scraping-grade subset; gate it on a small test262 subset rather than parity; keep the capability split so JS never gets filesystem/network authority. Rejected alternative: embedding QuickJS — not a port, and C+ has no need for a third-party JS engine if we want the showcase value | **Be honest with Haseeb:** a faithful full port is not realistic; Wave 1–2 is; Wave 3 is a stretch; test262 parity is out of scope |
| R2 | CSS + layout fidelity long tail (grid, tables, floats, margin collapse, line breaking) | High | Screenshots differ from Chrome on real sites | Wave 1 golden thresholds are on our CSS fixture set, not on arbitrary sites; Wave 2 adds grid/table/floats; per-page diff reports make drift visible | Accept; iterate per page |
| R3 | Fonts: shaping (GSUB/GPOS), bidi, system font discovery differences macOS vs Linux | Medium | Text metrics wrong → layout wrong | Wave 1 uses sfnt `cmap` + `glyf` + metrics + system SF/TTF from CoreText enumeration; shaping lands in Wave 2; golden text boxes measured against upstream binary on the *same* Mac (so the font set matches) | Accept |
| R4 | C+ toolchain limits (compile time on a 100k-LOC single project, fewer generic/error features than Blood, C-ABI shims for image encode) | Medium | Build times, friction | Split into separate `.cp` translation units per module; only two small `.c` shims (stb encode, CoreText font names); `--no-werror` in build.sh as other projects do; keep `--debug` builds usable; test compilation of ~10k LOC per stream early in Wave 1 | Verify in Wave 0 |
| R5 | Security model regression: Blood guarantees page code holds no capability; C+ has no effect system | Medium (once JS lands) | A script could read files / open sockets | All I/O behind `bb_net_http.hp`; `src/js` and `src/web` never include OS socket/file headers; review rule in `apps/bloodbrowser/README.md`; `SECURITY` notes in the README | Design now, enforce in Wave 3 |
| R6 | Golden capture depends on a released upstream binary and installed Chrome | Low | Test bootstrap | Binary is public (`v0.1.1`, macOS arm64); goldens are committed once so tests never need the binary; Chrome comparison is informational only | Fine |
| R7 | Licence / third-party data (upstream MIT; Unicode data, brotli, fonts) | Low | Legal hygiene | Copy upstream `LICENSE`/`THIRD-PARTY` notices into `apps/bloodbrowser/NOTICE.md`; generated Unicode tables carry their source header | Do in Wave 0 |
| R8 | Performance: naive C+ port slower than Blood's release binary | Medium | Benchmark table | Keep arena/index data layout (same as upstream); measure raster/layout early in Wave 1; optimise hot loops (`-O2` is `--release`) | Measure, report "slower/faster" |
| R9 | Scope creep from `serve`/CDP/MCP/agent | Medium | Waves never end | Waves are explicitly gated by acceptance criteria; CDP/BiDi/WebDriver/agent are Wave 4 and depend on Wave 3 | Hold the line |

## 8. Wave 1 recommendation and acceptance criteria

**Recommended Wave 1 scope:** the static browser + scraping core, exactly as
in §4's Wave 1 table — base, DOM, HTML (tokenizer + tree + encoding +
serializer), CSS (parse + selectors + cascade + computed, UA sheet), fonts
(metrics + outlines + system lookup), layout (block/inline/flex/positioned),
paint, raster (with PNG/JPEG encode), extract (text/links/metadata/markdown/
tables/select), net (HTTP/1.1 GET over OpenSSL, redirects, cookies, gzip/
deflate/br), CLI (`html`, `text`, `links`, `metadata`, `markdown`, `extract`,
`tables`, `screenshot`, `doctor`, `version`, `help`, `--html`, `--json`,
`--timings`, `-o`, `{n}`, exit codes). **No JavaScript.**

Acceptance criteria (all must hold, measured on this Mac):

1. `export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"; scripts/build-all.sh bloodbrowser`
   succeeds (release), no network; `apps/bloodbrowser/dist/bloodbrowser-macos-arm64`
   exists; the binary runs `bloodbrowser version` and `bloodbrowser --help`
   listing the Wave 1 commands and option names identical to upstream's CLI.
2. `bloodbrowser html <url>`, `text`, `links`, `metadata`, `markdown`,
   `extract --spec`, `tables --format csv|json` return exit 0 on the golden
   corpus and match the upstream goldens: HTML normalized equality ≥ 98% of
   fixture pages byte-identical after attribute-order/whitespace
   normalization; text/links/metadata/markdown/extract/tables equal to upstream
   output on ≥ 90% of fixtures (differences listed per page in the test log).
3. `bloodbrowser screenshot <url> -o out.png` produces a valid PNG; with
   `--viewport 640x480` dimensions are exactly 640×480; `--full-page` height
   equals the document height (matches upstream within 2%); `--format jpeg
   --quality 80` writes a valid JPEG; golden screenshot comparison: MAE ≤ 1.5%
   mean, ≥ 99% of pixels within ±16/255 on the synthetic CSS fixtures.
4. Plain HTTP(S) fetch: HTTPS with a real certificate (public site in a manual
   smoke run), loopback HTTPS with `--insecure`, redirect chain, chunked,
   gzip/deflate/brotli, cookies via `-b`/`--cookie-file`/`--cookie-jar`,
   `-H`, `-A`, `--timeout` (→ exit 5) all covered by `tests/bloodbrowser/test_net.py`.
5. `--html '<p>hi</p>'` renders/extracts without a URL; `--json` envelope has
   upstream's keys (`ok`, `data`/`content`/base64, `timings` under `--timings`);
   multi-URL with `{n}` writes numbered files; exit codes 0/2/3/4/5 as upstream.
6. `python3 -m pytest tests/bloodbrowser` passes on this Mac (≥ 60 test cases,
   loopback only, no external network).
7. `python3 benchmarks/bloodbrowser/bench.py` prints the table and
   `benchmarks/bloodbrowser/results.md` records measured numbers with the
   upstream binary and headless Chrome as baselines; wording uses
   faster/slower.
8. `apps/bloodbrowser/README.md` documents what is ported, what is not
   (JavaScript, PDF, service, protocols), build/run macOS+Linux, Windows
   notice, usage, test and benchmark commands; at least one screenshot in
   `docs/screenshots/bloodbrowser/`; notice file copied from upstream.
9. `apps/bloodbrowser/src/` contains no stubs: every Wave 1 header function
   has a real implementation; any deliberately limited behaviour is listed in
   the README ("Wave 1 limits").

## 9. Effort sizing

| Wave | Streams | Est. new C+ LOC | Est. wall-clock (parallel crew) |
| --- | ---: | ---: | --- |
| Wave 0 | 1 | ~1.5k + headers | 1 day |
| Wave 1 | 9 | ~90–100k | 2–4 days |
| Wave 2 | 8–10 | ~35–45k | 3–5 days |
| Wave 3 (JS subset) | 12–18 | ~60–90k | multi-week |
| Wave 4 (protocols, GL, crypto, WASM, AVIF) | 15+ | ~80–120k | multi-week |
| **Full parity (Waves 0–4)** | | **~300k+** | **not a single programme; treat as a roadmap** |

The honest summary: the static browser + scraper (Waves 0–2) is a realistic,
high-value showcase deliverable and is what this plan recommends starting;
the JavaScript engine is the single biggest risk and the reason a "full
faithful port" is a multi-wave, multi-month programme rather than a task.

---

## 10. References

- Upstream: `README.md`, `ROADMAP.md`, `docs/ARCHITECTURE.md`,
  `docs/BENCHMARKS.md`, `docs/CONFORMANCE.md`, `docs/CDP.md`,
  `docs/WEBDRIVER.md`, `docs/MCP.md`, `docs/TOOLS.md`, `pkg/*/package.blood`,
  `pkg/app/cli.blood`, `pkg/app/job.blood`, `tests/smoke/smoke.mjs`,
  `bench/demo.sh`.
- Pin: commit `7930f96`, tag `v0.1.1`; release asset
  `blood-browser-macos-arm64.gz` (`github.com/context-dot-dev/blood-browser`).
- Showcase conventions: `docs/CONVENTIONS.md` (layout, `build.sh` contract,
  tests, benchmarks), `~/.capy/drive/captain-c-plus-apps/CREW.md`.
