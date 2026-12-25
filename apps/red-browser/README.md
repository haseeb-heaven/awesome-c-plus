# red-browser — a native macOS browser (AppKit + WKWebView) written in C+

`red-browser` is a real, native macOS browser: an **AppKit** window with a
toolbar (back / forward, address field, new-tab button), a row of **tab
pills** and a **WKWebView** per tab. Pages are rendered by WebKit itself, not
by a text view. The CLI, address-bar normalizer and embedded start page are
Modern C+; a thin Objective-C engine bridge (`src/bridge.m`, plain C ABI)
owns only the Apple framework calls.

| Start page | A local page rendered by WebKit |
| --- | --- |
| ![red-browser start page](../../docs/screenshots/red-browser/red-browser-start.png) | ![red-browser local page](../../docs/screenshots/red-browser/red-browser-local.png) |

It is modelled on **Red** (Jordy / @Droppyformac): a browser with no
Chromium and no Electron, built on native AppKit + WebKit, with the tabs in a
pill strip, an address bar, and a tiny footprint. Red's source is not
public, so the behaviour was matched against the features described in its
launch post (native AppKit + WKWebView, tabs, address bar, non-persistent
storage, low idle CPU).

## Why C+?

The CLI, URL normalization, tab list and start page live in `src/main.cp`
with their API in `src/red_browser.h`, compiled by the C+ driver in its
default checked mode (`c+ build --release`). `src/bridge.h` declares the C ABI
the C+ side uses to hand URLs, the start page and the normalizer callback to
the native engine.

## Features

* **Native window** — AppKit `NSWindow` with a system toolbar and tab pills;
  `Cmd+T` opens a tab, `Cmd+W` closes one, `Cmd+1..9` selects a tab,
  `Cmd+L` focuses the address field, `Cmd+R` reloads, `Cmd+[` / `Cmd+]` go
  back/forward, `Cmd+Shift+]` / `Cmd+Shift+[` cycle tabs.
* **WKWebView per tab** — real WebKit rendering, back/forward history,
  `target=_blank` links open a new tab, failed loads show an in-window error
  page. A non-persistent `WKWebsiteDataStore` means nothing is written to
  disk.
* **Address bar** — every submitted entry is normalized by the C+ rule in
  `rb_normalize_url` (the engine calls back into C+): schemes are kept, bare
  hosts get `https://`, anything else becomes a DuckDuckGo search.
* **Tabs from the command line** — `red-browser URL1 URL2 …` opens one tab
  per URL; with no arguments the first tab shows the embedded start page.
* **Headless WebKit** — `--render <url>` loads the page in an off-screen
  WKWebView and prints the rendered title and text (used by the tests to
  prove WebKit is really doing the rendering).

## Usage

```sh
red-browser                        # open the browser on the start page
red-browser example.com            # normalize + open in a tab
red-browser https://a.dev https://b.dev   # several tabs
red-browser --render file:///path/page.html  # headless WebKit render (title + text)
red-browser --engine-check         # report whether WKWebView is available
red-browser --selftest             # headless URL/start-page checks (8 checks)
red-browser --normalize "chr"      # print the normalized URL for address-bar input
red-browser --dump-startpage       # print the embedded start page HTML
red-browser --version
```

Address-bar rules (`rb_normalize_url` in `src/main.cp`):

* already-schemed URLs (`http://`, `https://`, `file://`, `about:`, `data:`)
  are kept
* bare hosts/paths such as `example.com` or `localhost:8080` get `https://`
* anything else becomes a DuckDuckGo search query
* empty input loads `about:blank`

## Build

macOS only (AppKit + WebKit):

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./build.sh          # -> bin/red-browser and dist/red-browser-macos-arm64
```

`build.sh` compiles `src/bridge.m` with `clang -fobjc-arc`, then links the C+
binary against Cocoa / AppKit / WebKit. Windows/Linux builds are documented
in `build.ps1` as unsupported (no WKWebView there).

## Tests

```sh
python3 -m pytest tests/red-browser/test_red_browser.py -q    # 8 tests
```

The tests cover the headless URL rules, the start page, `--engine-check`, a
`--render` of a local page through real WebKit, opening a multi-tab window
and the GUI smoke test (window appears, process idles under 5 % CPU).

## Benchmarks

Measured on this Apple Silicon MacBook Pro (macOS 27, arm64) with
`benchmarks/red-browser/bench.py` (`./bin/red-browser --release` build):

| Metric | Value |
| --- | --- |
| Release binary size | 151,832 bytes |
| `--selftest` | ~3 ms |
| WebKit render of a local page (`--render`) | ~0.6 s (includes WebContent process launch) |
| GUI cold start to window | ~0.6 s |
| Idle CPU (after load) | ~0.0 % |
| Idle RSS | WebKit content process is separate |

See [benchmarks/red-browser/results.md](../../benchmarks/red-browser/results.md).

## Screenshots

![red-browser start page](../../docs/screenshots/red-browser/red-browser-start.png)

![red-browser rendering a local page in WKWebView](../../docs/screenshots/red-browser/red-browser-local.png)
