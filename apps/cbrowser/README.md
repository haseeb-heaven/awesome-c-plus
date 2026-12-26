# cbrowser — a native macOS browser (AppKit + WKWebView) written in C+

`CBrowser` is a real, native macOS web browser: an **AppKit** window with a
full toolbar (back, forward, home, reload/stop, address bar, history,
downloads, find, zoom), a **bookmarks bar** backed by a JSON store, **tab
pills** with a `+` button, a **find bar** with match counts, a searchable
**history window**, a **downloads panel** with progress, cancel and reveal,
**private windows**, a **settings window**, JS dialog and `window.open`
handling, error pages for failed loads, HTTP errors and untrusted TLS
certificates, session restore, and a **WKWebView** per tab. Pages are rendered
by WebKit itself, not by a text view. The CLI, address-bar normalizer, start
page and every persisted store (bookmarks, zoom, settings, history, session,
downloads) are Modern C+; a thin Objective-C engine bridge (`src/bridge.m`,
plain C ABI) owns only the Apple framework calls.

| Main window: toolbar, bookmarks, tabs | Start page |
| --- | --- |
| ![cbrowser main window](../../docs/screenshots/cbrowser/cbrowser-local.png) | ![cbrowser start page](../../docs/screenshots/cbrowser/cbrowser-start.png) |

| Find in page with match count | Searchable history window |
| --- | --- |
| ![cbrowser find in page](../../docs/screenshots/cbrowser/cbrowser-find.png) | ![cbrowser history window](../../docs/screenshots/cbrowser/cbrowser-history.png) |

| Settings | Downloads panel (progress, reveal, cancel) |
| --- | --- |
| ![cbrowser settings](../../docs/screenshots/cbrowser/cbrowser-settings.png) | ![cbrowser downloads panel](../../docs/screenshots/cbrowser/cbrowser-downloads.png) |

| HTTP error page (404) | TLS certificate interstitial |
| --- | --- |
| ![cbrowser HTTP 404 error page](../../docs/screenshots/cbrowser/cbrowser-http-error.png) | ![cbrowser TLS interstitial](../../docs/screenshots/cbrowser/cbrowser-tls-error.png) |

## Why C+?

The CLI, URL normalization, start page and all persistence live in
`src/main.cp` with their API in `src/cbrowser.h`, compiled by the C+ driver in
checked Safe mode (`c+ build --release`, no `--legacy-c`). `src/bridge.h`
declares the C ABI the C+ side uses to hand URLs, the start page and the
normalizer callback to the native engine, and the engine calls back into C+
for every store.

* **Address-bar normalizer** — schemes kept, bare hosts get `https://`
  (localhost / loopback gets `http://`), paths get `file://`, anything else
  becomes a query on the configured search engine (DuckDuckGo, Google, Bing,
  Brave Search, Startpage).
* **Bookmarks store** — `bookmarks.json` (`~/Library/Application Support/CBrowser/`,
  override with `--state-dir` or `CBROWSER_STATE_DIR`); de-dupes by URL and
  toggles entries add/remove.
* **Per-site zoom store** — `zoom.json` maps the normalized host to a
  percentage (50–300), persisted and re-applied on navigation.
* **Settings store** — `settings.json`: homepage, search engine, downloads
  folder, restore-session toggle.
* **History store** — `history.json`: most-recent-first, de-duplicated by URL,
  capped at 2,000 entries, with substring search.
* **Session store** — `session.json`: open tab URLs and the active tab index.
* **Downloads ledger** — `downloads.json`: URL, filename, absolute path,
  received/total bytes, state (`downloading`, `completed`, `cancelled`,
  `failed`) and start time.
* **Start page** — embedded HTML with the shortcut cheat-sheet.
  All stores write atomically (`.tmp` + `rename`).

## Features

* **Navigation** — Back, Forward, Home, Reload/Stop (button and icon swap while
  loading), hard reload (`⇧⌘R`), page progress bar, per-tab back/forward stack
  and swipe gestures; loading a different page clears the prior error state.
* **Address bar** — type a URL, a search term or a local path and press Return;
  every entry is normalized by C+ (`cb_normalize_url`). `⌘L` focuses and
  selects it; the address bar keeps the failed URL after a load error.
* **Tabs** — new, close, switch (`⌘1..9`, `⇧⌘]` / `⇧⌘[`, click pills), and
  **reopen closed tab** (`⇧⌘T`, last 25 closed URLs). Page title in the pill
  and window title; tabs are restored on the next launch.
* **Bookmarks** — one button per saved page on the bookmarks bar; the star
  button (`⌘D`) adds or removes the current page, persisted to
  `bookmarks.json`.
* **History** — every normal (non-private) visit is recorded in C+
  (`history.json`). `⌘Y` opens a searchable history window with Open, Delete
  and Clear All; double-click opens an entry in a new tab. History is cleared
  from the window or from Settings.
* **Downloads** — `WKDownload`-based with a downloads panel (`⌥⌘L`): live
  progress, **Cancel**, and **Reveal in Finder** when complete. Files go to
  the configured downloads folder (default `~/Downloads`) with de-duplicated
  filenames; each download is tracked in `downloads.json` and survives a
  relaunch as history. Links with `Content-Disposition: attachment` or
  non-displayable MIME types download instead of navigating.
* **Find in page (`⌘F`)** — find bar with Previous/Next (`⌘G` / `⇧⌘G`), live
  match search, match count on the page (`2 matches on page`), `Esc` closes.
* **Zoom (`⌘+` / `⌘−` / `⌘0`)** — step zoom 50–300 % through
  `WKWebView.pageZoom`; saved per site in `zoom.json` and re-applied on return.
* **JavaScript dialogs & popups** — real `NSAlert` sheets for `alert()`,
  `confirm()` and `prompt()`; `window.open()` / `target=_blank` open a new tab
  (with the opener's configuration and data store); `window.close()` closes
  the tab.
* **Error pages** — in-window error pages for failed loads (with the failed
  URL, WebKit error and Try Again), for **HTTP 4xx/5xx** responses (status code
  and reason) and for **untrusted TLS certificates** (explicit warning with
  *Back to Safety* and *Proceed (unsafe)*; overriding trusts that host for the
  session only).
* **TLS & authentication** — server trust is evaluated locally off the main
  thread (no OCSP stall); HTTP Basic/Digest challenges show a username/password
  sheet and retry with the supplied credential.
* **Private windows (`⇧⌘N`, `--private`)** — own window with an ephemeral
  `WKWebsiteDataStore`, a `Private` badge in the toolbar, and no history or
  session persistence.
* **Session restore** — open tabs and the active tab are saved as you browse
  and restored when CBrowser launches without URLs (toggle in Settings;
  `--no-restore` skips it once).
* **Settings (`⌘,`)** — homepage, search engine, downloads folder picker,
  restore-session toggle, Clear Browsing History, Clear Cookies & Site Data.
* **Multiple windows** — `⌘N` opens a regular window, `⇧⌘N` a private one.
* **Headless WebKit** — `--render <url>` renders in an off-screen WKWebView and
  prints title + text (HTTP errors reported as failures); `--snapshot` renders
  the real window/panels to a PNG.
* **In-process UI autotest** — `--engine-autotest` drives a real window against
  a local test server and checks navigation, tabs, dialogs, `window.open`,
  HTTP errors, downloads, TLS, private windows, session, find, zoom, HTTP auth
  and the address bar.

### Keyboard shortcuts

| Shortcut | Action |
| --- | --- |
| `⌘L` | Focus the address bar |
| `⌘T` / `⌘W` | New tab / close active tab |
| `⇧⌘T` | Reopen the most recently closed tab |
| `⌘1` … `⌘9` | Switch to tab 1–9 |
| `⇧⌘]` / `⇧⌘[` | Next / previous tab |
| `⌘N` / `⇧⌘N` | New window / new private window |
| `⌘[` / `⌘]` | Back / Forward |
| `⌘R` / `⇧⌘R` | Reload / reload from origin |
| `⌘F`, `⌘G`, `⇧⌘G` | Find in page, next match, previous match |
| `⌘+` / `⌘−` / `⌘0` | Zoom in / out / reset (persisted per site) |
| `⌘D` | Add or remove the current page's bookmark |
| `⌘Y` | Show history |
| `⌥⌘L` | Show downloads |
| `⌘,` | Settings |
| `Esc` | Close the find bar or stop a loading page |

## Usage

```sh
cbrowser                              # open (restores the previous session or the start page)
cbrowser example.com                  # normalize + open in a tab
cbrowser https://a.dev https://b.dev  # several tabs
cbrowser --private example.com        # open a private window
cbrowser --no-restore                 # launch without restoring the session
cbrowser --render file:///path/page.html   # headless WebKit render (title + text)
cbrowser --engine-check               # report whether WKWebView is available
cbrowser --selftest                   # URL/start-page/store checks (39 checks)
cbrowser --normalize "chr"            # print the normalized URL for address-bar input
cbrowser --dump-startpage             # print the embedded start page HTML
cbrowser --state-dir <dir>            # override the JSON state directory
cbrowser --bookmark-add <url> [title]
cbrowser --bookmark-remove <url>      --bookmark-toggle <url> [title]
cbrowser --list-bookmarks             --dump-bookmarks
cbrowser --zoom-get <url>             --zoom-set <url> <percent>
cbrowser --settings-get <key>         --settings-set <key> <value>
cbrowser --dump-settings
cbrowser --history-add <url> [title]  --list-history [limit]
cbrowser --search-history <q>         --history-remove <url>  --clear-history
cbrowser --session-save <url>...      --session-dump          --session-clear
cbrowser --downloads-list             --downloads-clear
cbrowser --snapshot <out.png> [--snapshot-panel main|find|history|settings|downloads]
cbrowser --engine-autotest <base-url> [--autotest-tls <https-url>]
cbrowser --engine-autotest-restore
cbrowser --version
```

Address-bar rules (`cb_normalize_url` in `src/main.cp`):

* already-schemed URLs (`http://`, `https://`, `file://`, `about:`, `data:`,
  `view-source:`, `javascript:`) are kept
* bare hosts such as `example.com` get `https://`; loopback hosts
  (`localhost`, `127.0.0.1`, `[::1]`) get `http://`
* `/absolute/path` and `./relative` become `file://` URLs
* anything else becomes a search query on the configured search engine
* empty input loads `about:blank`

## Compatibility & platform matrix

| Area | Support | Notes |
| --- | --- | --- |
| macOS 13+ arm64 / x86_64 | ✅ | AppKit + WKWebView; primary target, built and tested on arm64 |
| macOS app bundle / signing / notarization | ❌ | ships as a standalone Mach-O executable; no `.app` bundle or codesign |
| Linux / Windows GUI | ❌ | WKWebView is Apple-only; the C+ CLI/store core is portable C-like code and `build.ps1` documents the unsupported status |
| Web platform (HTML5, CSS, JS, WebGL, media) | ✅ | whatever the system WebKit supports |
| Cookies / storage in normal windows | ✅ | persistent `WKWebsiteDataStore` |
| Private windows | ✅ | ephemeral data store, no history/session writes |
| Extensions / userscripts | ❌ | not implemented |
| Web Inspector / DevTools | ❌ | no built-in inspector UI (system WebKit only) |
| Downloads: progress / cancel / reveal | ✅ | `WKDownload`, no pause/resume yet |
| TLS errors | ✅ | interstitial + per-session override; no persistent exception store or client-cert UI |
| HTTP auth | ✅ | Basic/Digest sheet; no Keychain saving |
| Bookmarks | ✅ bar + toggle | no dedicated bookmark manager window / folders |
| History | ✅ | search, open, delete, clear; no date grouping or sync |
| Session restore | ✅ | open tabs + active tab; single window, no crash recovery |
| Password manager / autofill | ❌ | rely on the page's own fields |
| Printing / export PDF | ❌ | not implemented |
| Sync | ❌ | local JSON files only |

### Honest gaps

* The GUI is macOS-only and shipped as a raw binary (no app bundle, icon,
  Gatekeeper signing or notarization).
* No extensions, no built-in DevTools, no print/export-to-PDF, no password
  manager or autofill, no bookmark folders/manager, no tab drag-reorder or
  pinned tabs, no downloads pause/resume.
* TLS overrides and HTTP credentials are kept in memory for the session only;
  client certificates are not supported.
* Session restore covers open tabs of the last window; it is not a crash
  recovery journal with form state.
* UI behaviour is verified by the in-process `--engine-autotest` harness (a
  real window and WKWebView driven through the native delegates) plus
  offscreen snapshots, not by an external UI-automation driver.
* Screenshots are rendered by the in-app `--snapshot` path because the build
  machine's display was locked; they show the real AppKit chrome composited
  with a real WKWebView snapshot.

## Build

macOS only (AppKit + WebKit):

```sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
./build.sh          # -> bin/cbrowser and dist/cbrowser-macos-arm64
```

`build.sh` compiles `src/bridge.m` with `clang -fobjc-arc`, then builds the C+
source (`c+ build src/main.cp --release --sanitize=none --no-werror`) and links
it against Cocoa / AppKit / WebKit / Security. Windows/Linux builds are
documented in `build.ps1` as unsupported (no WKWebView there).

## Tests

```sh
python3 -m pytest tests/cbrowser/test_cbrowser.py -q    # 18 tests
```

The suite covers the C+ core (`--selftest` with 39 checks, URL rules
including search engines, bookmarks, per-site zoom, settings, history,
session, downloads), the CLI stores, a real headless WebKit render, HTTP error
detection, a full in-process engine autotest against a local HTTP server
(navigation, tabs, reopen, JS dialogs, `window.open`, HTTP 404 page, real
downloads + cancel, TLS interstitial + override, private window, session,
find, zoom, HTTP Basic auth, address bar), session restore, and a GUI process
smoke test. Zero external network; set `CBROWSER_SKIP_BUILD=1` to reuse an
existing binary.

## Benchmarks

Measured on this Apple Silicon MacBook Pro (macOS 26/27, arm64) with
`benchmarks/cbrowser/bench.py` (`./bin/cbrowser`, release build):

| Metric | Value |
| --- | --- |
| Release binary size | 393,400 bytes |
| `--selftest` (39 checks, median of 3) | 20.1 ms |
| Headless WebKit render of `home.html` (median of 3) | 276.1 ms |
| Idle CPU (after load) | 0.0 % |
| Idle RSS (app process) | 115,504 KB |
| GUI cold start | not measured this run (display locked) — see results.md |

See [benchmarks/cbrowser/results.md](../../benchmarks/cbrowser/results.md) for
method, raw output and the honest note about GUI startup timing.

## Screenshots

![cbrowser rendering a local page in WKWebView](../../docs/screenshots/cbrowser/cbrowser-local.png)

![cbrowser find-in-page with match count](../../docs/screenshots/cbrowser/cbrowser-find.png)

![cbrowser history window](../../docs/screenshots/cbrowser/cbrowser-history.png)

![cbrowser settings window](../../docs/screenshots/cbrowser/cbrowser-settings.png)

![cbrowser downloads panel](../../docs/screenshots/cbrowser/cbrowser-downloads.png)

![cbrowser TLS certificate interstitial](../../docs/screenshots/cbrowser/cbrowser-tls-error.png)
