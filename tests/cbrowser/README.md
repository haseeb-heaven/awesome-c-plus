# cbrowser tests

```sh
python3 -m pytest tests/cbrowser/test_cbrowser.py -q
```

Builds `apps/cbrowser/build.sh`, then exercises:

- **C+ core CLI**: `--selftest` (39 checks: URL rules, search-engine setting,
  start page, bookmarks, per-site zoom, settings, history, session, downloads),
  `--normalize`, `--dump-startpage`, `--version`, `--help`, bookmark, zoom,
  settings, history and session stores through `--state-dir`.
- **Headless WebKit**: `--engine-check`, `--render` of a local page (real
  WebKit), and `--render` of a 404 (reported as `HTTP 404`).
- **In-process engine autotest**: starts a local HTTP server on 127.0.0.1
  (pages, 404, attachment download, slow download, Basic auth) and a local
  self-signed HTTPS server when `openssl` is available, then drives the real
  AppKit window via `--engine-autotest`: window visibility, navigation
  back/forward, tabs, reopen closed tab, JS alert/confirm/prompt,
  `window.open`, HTTP error page, download write + ledger + cancel, TLS
  interstitial + user override, private window history isolation, session
  save, find-in-page, zoom, HTTP Basic auth and address-bar navigation.
- **Session restore**: saves a session then runs `--engine-autotest-restore`
  and asserts the tabs, URL and active index come back.
- **GUI smoke**: launches the app on the local sample page and asserts the
  process stays alive with idle CPU under 5 %.

Zero external network (only 127.0.0.1). Set `CBROWSER_SKIP_BUILD=1` to reuse
an existing binary.
