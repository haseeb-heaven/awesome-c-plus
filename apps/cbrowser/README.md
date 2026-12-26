# cbrowser — a native macOS browser (AppKit + WKWebView) written in C+

`CBrowser` is a real, native macOS browser: an **AppKit** window with a
full toolbar (back, forward, home, reload/stop, address bar, find, zoom),
a **bookmarks bar** backed by a small JSON store, **tab pills** with a `+`
button, a **find-in-page** bar, an error page and a **WKWebView** per tab.
Pages are rendered by WebKit itself, not by a text view. The CLI, address-bar
normalizer, start page, bookmarks store and per-site zoom store are Modern
C+; a thin Objective-C engine bridge (`src/bridge.m`, plain C ABI) owns only
the Apple framework calls.

| Main window: toolbar, bookmarks, tabs | Start page |
| --- | --- |
| ![cbrowser main window](../../docs/screenshots/cbrowser/cbrowser-local.png) | ![cbrowser start page](../../docs/screenshots/cbrowser/cbrowser-start.png) |

| Find in page | Loading indicator + Stop button |
| --- | --- |
| ![cbrowser find in page](../../docs/screenshots/cbrowser/cbrowser-find.png) | ![cbrowser loading indicator and stop button](../../docs/screenshots/cbrowser/cbrowser-loading.png) |

| Error page for a failed load |
| --- |
| ![cbrowser error page](../../docs/screenshots/cbrowser/cbrowser-error.png) |

It started as a tiny Red-style native browser (no Chromium, no Electron) and
grew into a full tabbed browser with bookmarks, find-in-page, zoom and a
proper toolbar.

## Why C+?

The CLI, URL normalization, start page, bookmarks JSON store, per-site zoom
store and the `--selftest` live in `src/main.cp` with their API in
`src/cbrowser.h`, compiled by the C+ driver in its default checked mode
(`c+ build --release`, no `--legacy-c`). `src/bridge.h` declares the C ABI
the C+ side uses to hand URLs, the start page and the normalizer callback to
the native engine, and the engine calls back into C+ for bookmarks and zoom.

* **Bookmarks store** — `bookmarks.json` (`~/Library/Application Support/CBrowser/`,
  override with `--state-dir` or `CBROWSER_STATE_DIR`) holds `{title, url}` entries;
  C+ writes escaped JSON, reads it back on launch, de-dupes by URL and toggles
  entries add/remove.
* **Per-site zoom store** — `zoom.json` maps the normalized host (`example.com`,
  `file`, `start`) to a percentage (50–300); C+ clamps, persists and looks up the
  zoom on every navigated page.
* **Start page** — embedded HTML with the shortcut cheat-sheet, returned by
  `--dump-startpage`.
* **Address-bar normalizer** — schemes kept, bare hosts get `https://`, paths get
  `file://`, anything else becomes a DuckDuckGo query.

## Features

* **Toolbar** — Back, Forward, Home, Reload/Stop (the button and icon swap while
  loading), address bar, Find in page, Zoom out / zoom level / Zoom in.
* **Address bar** — type a URL, a search term or a local path and press Return;
  every entry is normalized by C+ (`cb_normalize_url`). `Cmd+L` focuses and selects it.
* **Bookmarks bar** — one button per saved page; the star button on the right adds
  or removes the current page (also `Cmd+D`), persisted to `bookmarks.json`.
* **Tabs** — new/close/switch with tab pills and a `+` button; `Cmd+T`, `Cmd+W`,
  `Cmd+1..9`, `Cmd+Shift+]` / `Cmd+Shift+[` cycle tabs. The page title appears in
  the tab pill and the window title (`Page — CBrowser`).
* **Loading indicator** — a thin progress bar under the chrome shows WebKit's
  `estimatedProgress` while a page loads; the toolbar button becomes **Stop**
  (also `Esc`).
* **Error page** — failed loads show an in-window page with the failed URL, the
  WebKit error and a **Try Again** link instead of a blank view; the address bar
  keeps the failed URL.
* **Find in page (Cmd+F)** — a find bar with previous/next match buttons and a
  `Match found` / `No matches` status; `Esc` closes it.
* **Zoom (Cmd + / − / 0)** — step zoom 50–300 % through `WKWebView.pageZoom`;
  the zoom level is saved per site in `zoom.json` and re-applied when you visit
  that site again.
* **Shortcuts** — `Cmd+L` address, `Cmd+R` reload, `Cmd+[` / `Cmd+]` back/forward,
  `Cmd+T` new tab, `Cmd+W` close tab, `Cmd+1..9` switch tab, `Cmd+F` find,
  `Cmd+D` bookmark, `Cmd+Shift+]` / `[` cycle tabs.
* **Tabs from the command line** — `cbrowser URL1 URL2 …` opens one tab per URL;
  with no arguments the first tab shows the embedded start page.
* **Headless WebKit** — `--render <url>` loads the page in an off-screen WKWebView
  and prints the rendered title and text (used by the tests to prove WebKit is
  really rendering).

### Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| `Cmd+L` | Focus the address bar |
| `Cmd+T` / `Cmd+W` | New tab / close active tab |
| `Cmd+1` … `Cmd+9` | Switch to tab 1–9 |
| `Cmd+Shift+]` / `Cmd+Shift+[` | Next / previous tab |
| `Cmd+[` / `Cmd+]` | Back / Forward |
| `Cmd+R` | Reload (Stop while loading) |
| `Cmd+F` | Find in page |
| `Cmd+` / `Cmd−` / `Cmd+0` | Zoom in / out / reset (persisted per site) |
| `Cmd+D` | Add or remove the current page's bookmark |
| `Esc` | Close the find bar or stop a loading page |

## Usage

```sh
cbrowser                        # open the browser on the start page
cbrowser example.com            # normalize + open in a tab
cbrowser https://a.dev https://b.dev   # several tabs
cbrowser --render file:///path/page.html  # headless WebKit render (title + text)
cbrowser --engine-check         # report whether WKWebView is available
cbrowser --selftest             # URL/start-page/bookmarks/zoom checks (18 checks)
cbrowser --normalize "chr"      # print the normalized URL for address-bar input
cbrowser --dump-startpage       # print the embedded start page HTML
cbrowser --state-dir <dir>      # override the JSON state directory
cbrowser --bookmark-add <url> [title]
cbrowser --bookmark-remove <url>
cbrowser --bookmark-toggle <url> [title]
cbrowser --list-bookmarks       # title<TAB>url per saved bookmark
cbrowser --dump-bookmarks       # print bookmarks.json
cbrowser --zoom-get <url>       # print the stored zoom for the URL's site
cbrowser --zoom-set <url> <percent>
cbrowser --version
```

Address-bar rules (`cb_normalize_url` in `src/main.cp`):

* already-schemed URLs (`http://`, `https://`, `file://`, `about:`, `data:`)
  are kept
* bare hosts/paths such as `example.com` or `localhost:8080` get `https://`
* anything else becomes a DuckDuckGo search query
* empty input loads `about:blank`

## Build

macOS only (AppKit + WebKit):

```sh
export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
./build.sh          # -> bin/cbrowser and dist/cbrowser-macos-arm64
```

`build.sh` compiles `src/bridge.m` with `clang -fobjc-arc`, then builds the C+
source in the default Safe mode (`c+ build src/main.cp --release --sanitize=none
--no-werror`) and links it against Cocoa / AppKit / WebKit. Windows/Linux
builds are documented in `build.ps1` as unsupported (no WKWebView there).

## Tests

```sh
python3 -m pytest tests/cbrowser/test_cbrowser.py -q    # 10 tests
```

The tests cover the headless URL rules, the start page, `--engine-check`, a
`--render` of a local page through real WebKit, bookmark add/list/remove/toggle
persistence through `--state-dir`, per-site zoom persistence and clamping,
opening a multi-tab window and the GUI smoke test (window appears, process
idles under 5 % CPU).

## Benchmarks

Measured on this Apple Silicon MacBook Pro (macOS 27.2.1, arm64) with
`benchmarks/cbrowser/bench.py` (`./bin/cbrowser --release` build):

| Metric | Value |
| --- | --- |
| Release binary size | 196,328 bytes |
| `--selftest` (18 checks) | 106.8 ms |
| GUI cold start to window | 2,998.1 ms |
| Idle CPU (after load) | 0.0 % |
| Idle RSS (app process) | 26,672 KB |

See [benchmarks/cbrowser/results.md](../../benchmarks/cbrowser/results.md).

## Screenshots

![cbrowser rendering a local page in WKWebView](../../docs/screenshots/cbrowser/cbrowser-local.png)

![cbrowser find-in-page over the guide page](../../docs/screenshots/cbrowser/cbrowser-find.png)

![cbrowser error page for a missing local file](../../docs/screenshots/cbrowser/cbrowser-error.png)
