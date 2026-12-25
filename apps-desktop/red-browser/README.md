# red-browser — tiny native browser

A tiny native macOS browser written in C+: an AppKit window chrome with back/forward, an address bar, a built-in start page, and a `WKWebView` rendering engine. Idle CPU is ~0% because there are no timers or polling loops.

| Start page | Local page rendered by WebKit |
| --- | --- |
| ![red-browser start page](../../docs/screenshots/red-browser/red-browser-start.png) | ![red-browser local page](../../docs/screenshots/red-browser/red-browser-local.png) |

## Why C+?

The CLI, URL normalization and embedded start page are C+ (`.cp`) compiled with the C+ driver; the AppKit + WebKit window is a small Objective-C shim (`src/browser.m`) linked into the same release binary. Since the alpha 0.3.3 analyzer does not handle Objective-C interop or the manual URL helpers, the driver is invoked with `--legacy-c` (plain-C lowering) and `--release` (-O2).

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

Linux: `./build.sh` builds the headless CLI (the WKWebView window is macOS-only).
Windows: see `build.ps1` (GUI unsupported: AppKit/WKWebView are Apple frameworks; headless command documented).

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
