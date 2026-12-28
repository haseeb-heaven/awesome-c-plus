# cplus-browser-agent

A Modern C+ port of **blood-browser** (`context-dot-dev/blood-browser`, MIT),
the headless browser and static scraper written from scratch in Blood.
`cplus-browser-agent` is the headless agent/browser; the name `cplus-browser`
is reserved for the interactive GUI port.

> **Status: Wave 0 scaffold.** Only `help`, `version`, `doctor` and
> `--selftest` are implemented. Every scraping/rendering command (`html`,
> `text`, `links`, `metadata`, `markdown`, `extract`, `tables`, `screenshot`)
> prints an honest "not implemented yet" and exits 1 until the Wave 1 streams
> land. See [docs/plans/blood-browser-port.md](../../docs/plans/blood-browser-port.md).

## What it will do

Mirror the upstream blood-browser v0.1.1 CLI surface (names identical):

| Command | Output |
| --- | --- |
| `html` | serialized DOM after load |
| `text` | plain text (`--selector`) |
| `links` | JSON array of `{url, text, rel, internal}` |
| `metadata` | JSON title/meta/canonical/OpenGraph/JSON-LD/microdata |
| `markdown` | GFM (`--main-only`, `--no-links`, `--no-images`) |
| `extract --spec JSON` | selector-driven JSON extraction |
| `tables --format json\|csv` | table cells |
| `screenshot` | PNG/JPEG (`-o`, `--viewport`, `--full-page`, `--selector`) |
| `doctor`, `version`, `help` | host checks and usage |
| `pdf`, `eval`, `render`, `serve`, `mcp`, `agent`, `run` | later waves |

Exit codes: 0 success, 2 usage, 3 I/O, 4 load or policy, 5 timeout, 6 render
or worker. A bare URL defaults to `https://` (`http://` for localhost);
`--html '<p>hi</p>'` takes literal HTML.

## Build

Requires **C+ 0.4.0-alpha**. `build.sh` looks for `$CPLUS`,
`~/.capy/work/cplus-sdk-0.4.0/bin/c+`, then `c+` on PATH.

```bash
# macOS / Linux (release build; copies dist/cplus-browser-agent-macos-arm64)
bash build.sh
# debug build
bash build.sh --debug
# run the stub
./run.sh version
./run.sh --help
./run.sh --selftest
./run.sh doctor
```

Windows: `build.ps1` prints an explicit unsupported notice (no C+ Windows
toolchain / OpenSSL / zlib / brotli path yet, same as `apps/ccurl`).

## Wave 0 contract

Frozen shared headers live in `src/include/` (single owner per module; see
the plan §3.2 and §4):

| Header | Module owner (Wave 1) |
| --- | --- |
| `cb_base.hp` | W1-1 base + raster |
| `cb_dom.hp` | W1-2 dom + html |
| `cb_html.hp` | W1-2 dom + html |
| `cb_css.hp` | W1-3 css-parse / W1-4 css-cascade |
| `cb_fonts.hp` | W1-5 fonts |
| `cb_layout.hp` | W1-6 layout |
| `cb_paint.hp` | W1-7 paint |
| `cb_raster.hp` | W1-1 base + raster |
| `cb_extract.hp` | W1-8 extract |
| `cb_net.hp` | W1-9 net + cli |
| `cb_cli.hp` | W1-9 net + cli |
| `cb_js.hp` | Wave 3 (declared only) |
| `cb_print.hp` | Wave 2 (declared only) |

Data model: arenas and `uint32_t` indexes (nodes, boxes, text runs) and
interned strings (`uint32_t`) for tag/attribute/property names — the same
shape as upstream. `src/base/cb_base.cp` implements the arena, interner,
byte buffer and geometry helpers used by `--selftest`.

Capability rule: `src/net/` is the only module allowed to touch sockets or
files; parse/style/layout/paint/extract never take an fd or path.

## Tests and goldens

```bash
python3 -m pytest tests/cplus-browser-agent -q
```

`tests/cplus-browser-agent/fixtures/golden/` holds outputs captured once from
the upstream `blood-browser` v0.1.1 macOS arm64 release binary over a
loopback HTTP server (`tools/capture_goldens.py`, manifest pins the upstream
tag, commit and binary sha256).

## Not ported yet

HTML/CSS/layout/paint/raster/fonts/extract/net/cli modules, JavaScript
(Wave 3), PDF (Wave 2), `serve`/CDP/WebDriver/MCP/agent (Wave 4).
