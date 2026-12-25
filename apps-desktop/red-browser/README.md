# red-browser — tiny native browser

A tiny native browser written in C+: a Modern C+ SDL3 window with an address bar, URL normalization, a built-in start page and a plain-text page view. Idle CPU stays near zero.

| Start page | Local page rendered by WebKit |
| --- | --- |
| ![red-browser start page](../../docs/screenshots/red-browser/red-browser-start.png) | ![red-browser local page](../../docs/screenshots/red-browser/red-browser-local.png) |

## Why C+?

The CLI, URL normalization, embedded start page and SDL3 window/UI all live in C+ (`src/main.cp` with its API in `src/red_browser.h`), compiled in C+'s default checked mode (`c+ build --release`) on the C+ stdlib SDL3 facade (`stdlib/gfx_sdl3.hp`, `stdlib/input.hp`).

## Usage

```sh
red-browser [url]                  # open the window, optionally navigating to url
red-browser --selftest             # headless URL/start-page checks (8 checks)
red-browser --normalize "chr"      # print the normalized URL for address-bar input
red-browser --dump-startpage       # print the embedded start page HTML
red-browser --version
```

Address-bar rules (implemented in `src/main.cp`, `rb_normalize_url`):

* already-schemed URLs (`http://`, `https://`, `file://`, `about:`, `data:`) are kept
* bare hosts/paths such as `example.com` or `localhost:8080` get `https://`
* anything else becomes a DuckDuckGo search query
* empty input loads `about:blank`

In the window: back/forward buttons follow `canGoBack`/`canGoForward`; Return in the address bar navigates; the web view uses a non-persistent data store so nothing is written to disk.

## Build

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./build.sh          # -> bin/red-browser and dist/red-browser/red-browser-macos-arm64
```

Linux: `./build.sh` builds the same SDL3 app (install SDL3 development files).
Windows: see `build.ps1` (requires SDL3 development files).

## Tests

```sh
python3 -m pytest tests/red-browser/test_red_browser.py -q    # 6 tests
```

The GUI test launches the binary with `samples/home.html`, waits for the window to appear via CoreGraphics window list, and asserts CPU stays low while idle.

## Benchmarks

Measured on this Apple Silicon MacBook Pro (macOS 27, arm64) with `benchmarks/red-browser/bench.py`:

| Metric | Value |
| --- | --- |
| Release binary size | 78,760 bytes |
| `--selftest` | 5.59 ms |
| GUI cold start to window | 357 ms |
| Idle CPU (after load) | 0.0 % |
| Idle RSS | 112.9 MB (WebKit content process is separate) |

See [benchmarks/red-browser/results.md](../../benchmarks/red-browser/results.md).
