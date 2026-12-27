# cpostman — API development studio in C+

`cpostman` is a Postman-style HTTP client written in Modern C+ 0.4.0-alpha: an
SDL3 desktop studio for building requests (method, URL, query, headers, JSON /
form / raw body, auth helpers), plus a headless CLI for scripted API calls.
Collections, environments and request history are saved to one JSON workspace;
responses show status, headers, timing, size and pretty-printed JSON; every
request can be exported as a ready-to-run `curl` command.

![cpostman studio window with the Sample API collection, a GET {{baseUrl}}/users request and a pretty-printed 200 response](../../docs/screenshots/cpostman/studio.png)

## Why C+

The request pipeline is hot, allocation-heavy string work — URL splitting,
percent-encoding, JSON parsing and pretty-printing — sitting between libcurl
and an SDL3 window. C+ keeps that C-speed core and the C ABI that `libcurl`
and `SDL3` expect, while giving the project checked pointer annotations
(`CPLUS_NULLABLE`), deterministic cleanup helpers and one compiler for both the
GUI and the CLI binary. There is no Objective-C or C shim: the whole tool is a
single `.cp` translation unit built in the compiler's default safe mode (`c+
src/cpostman.cp --release`, no `--legacy-c`).

## Features

- **Request builder** — GET / POST / PUT / PATCH / DELETE / HEAD / OPTIONS;
  URL with query parameters (merged with any query already in the URL and
  percent-encoded on send); repeatable request headers; body modes `none`,
  `json`, `form` (`application/x-www-form-urlencoded`) and `raw`
  (`text/plain`); automatic `Content-Type` and `Accept` defaults.
- **Auth helpers** — Bearer token (`Authorization: Bearer …`), Basic
  (`user:pass` → Base64 `Authorization: Basic …`), API key in a header
  (`apikey:Name:Value`) or in the query string (`apikey-query:Name:Value`).
- **Environments and `{{variables}}`** — named environments with key/value
  variables; `{{baseUrl}}`, `{{token}}`, … are substituted in the URL, query
  values, header values, body and auth fields. A missing variable is a hard
  error (`undefined variable: name`), never a silently broken request.
- **Collections saved to JSON** — requests grouped in named collections; the
  workspace file holds `collections`, `environments` and `history`. Saves are
  atomic (write temp + rename). The default workspace is
  `~/.cpostman/workspace.json` and ships with a `Sample API` collection and
  `local` / `httpbin` environments; `--workspace FILE` or
  `CPOSTMAN_WORKSPACE` override the path.
- **Response viewer** — status badge + reason phrase, total time in ms,
  response size, content type, every response header, pretty-printed JSON
  body (2-space indent) or raw body, and an error state for transport
  failures. Redirects are followed (up to 5 hops).
- **Request history** — the last 50 requests (method, resolved URL, status,
  time, size) are recorded and listed; the newest is first. Clicking a history
  row in the GUI reloads its method and URL.
- **curl code-snippet export** — the `snippet` command and the studio's
  **Code** tab show the exact `curl` invocation including headers, auth,
  body, `--insecure` and `--max-time`.
- **TLS certificate skip** — `-k` / `--insecure` and the GUI option disable
  libcurl's peer/host verification for self-signed test servers.
- **Headless CLI** — `send`, `snippet`, `collection`, `env`, `history`,
  `url parse`, `bench`, `--selftest`, `--help`, `--version`.
- **SDL3 studio GUI** — dark sidebar with collections + history, environment
  switcher, method/URL/send bar, Params / Headers / Body / Auth / Code tabs,
  a scrollable response viewer (Pretty / Raw / Headers) and a SAVE REQUEST
  button that appends the current request to the workspace.

## Build

Requires the C+ compiler **0.4.0-alpha** plus SDL3 and libcurl development
files.

```sh
# macOS (Homebrew)
brew install sdl3 curl
bash apps/cpostman/build.sh            # -> apps/cpostman/bin/cpostman
# release copy: apps/cpostman/dist/cpostman-macos-arm64

# Ubuntu / Debian
sudo apt-get install libsdl3-dev libcurl4-openssl-dev
bash apps/cpostman/build.sh
```

`build.sh` honors `$CPLUS` (falling back to `c+` on `PATH`, then
`~/.capy/work/cplus-sdk/bin/c+`), accepts `--release` (default) or `--debug`,
and prints `bin/cpostman` as its last line. From the repository root:
`scripts/build-all.sh cpostman`.

**Windows** — see [build.ps1](build.ps1). The C+ 0.4.0-alpha release includes Windows x64/arm64 compiler archives; cpostman also needs SDL3 + libcurl from vcpkg. The script prints the exact command to use once `c+.exe` and those libraries are available (not run in this macOS batch).

## Usage

### Studio GUI

```sh
./apps/cpostman/bin/cpostman                     # opens ~/.cpostman/workspace.json
./apps/cpostman/bin/cpostman gui --workspace my-api.json
```

- Click a request in **COLLECTIONS** to load it; click a row in **HISTORY**
  to reload its method + URL.
- Edit the URL directly, then click **SEND** (or press `Cmd/Ctrl+Enter`).
- **Params** (`key=value` per line), **Headers** (`Name: value` per line),
  **Body** (click the `BODY:` chip to cycle JSON / FORM / RAW / NONE) and
  **Auth** (click the `AUTH:` chip to cycle NONE / BEARER / BASIC / API KEY)
  are free-text editors — click a field to focus, `Tab` toggles URL ↔ field.
- **Code** shows the live `curl` snippet for what is currently in the editor.
- **SAVE REQUEST** (`Cmd/Ctrl+S`) appends the current request to the
  selected collection; the environment chip at the bottom cycles the active
  environment (and saves it).
- Response tabs: **Pretty** (formatted JSON), **Raw**, **Headers**; scroll
  with the mouse wheel, arrow keys or Page Up / Page Down.
- `Esc` or `Cmd/Ctrl+Q` quits.

`gui --shot FILE.png [--run]` renders the studio, optionally sends the loaded
request first, and writes a PNG of the window (used for the screenshot above
and in CI). `--run` is also handy for a quick smoke check.

### Headless CLI

```sh
# send a GET with query + header, JSON output envelope
cpostman send https://api.example.com/users \
  -q page=1 -H 'Accept: application/json' --json

# POST JSON with a bearer token, skip TLS verification
cpostman send -X POST https://localhost:8443/users \
  -d '{"name":"Ada"}' --auth bearer:TOKEN -k

# form body + basic auth
cpostman send -X POST http://127.0.0.1:8080/login \
  -d 'user=ada&pw=secret' --body-mode form --auth basic:ada:secret

# API key in a header / in the query string
cpostman send http://127.0.0.1:8080/me --auth apikey:X-Api-Key:s3cret
cpostman send http://127.0.0.1:8080/me --auth apikey-query:key:s3cret

# print the curl command instead of sending
cpostman snippet -X POST http://127.0.0.1:8080/users -d '{"a":1}' --auth bearer:tok

# collections and environments
cpostman env set local baseUrl http://127.0.0.1:8080 --workspace api.json
cpostman env use local --workspace api.json
cpostman collection list --workspace api.json
cpostman collection run "Sample API/List users" --workspace api.json
cpostman history list --workspace api.json
cpostman history clear --workspace api.json

# parse a URL, run the built-in checks, micro-benchmark the request layers
cpostman url parse 'https://api.example.com:8443/v1/users?page=2'
cpostman --selftest
cpostman bench --iters 50000
```

`send` text output (default) prints:

```text
HTTP 200 OK (1.2 ms, 70 bytes)
content-type: application/json
...

{
  "users": [...]
}
```

`--raw` prints the body verbatim, `--json` prints a machine-readable envelope
(`ok`, `status`, `reason`, `ms`, `bytes`, `contentType`, `method`, `url`,
`headers`, `body`). Exit codes: `0` request completed (any HTTP status,
including 4xx/5xx), `2` usage error, transport failure (DNS, connect,
certificate, timeout) or undefined variable / invalid workspace.

### Workspace format

```json
{
  "version": 1,
  "collections": [
    { "name": "Sample API", "requests": [
      { "name": "Create user", "method": "POST", "url": "{{baseUrl}}/users",
        "headers": [ { "key": "Accept", "value": "application/json", "enabled": true } ],
        "query": [], "bodyMode": "json",
        "body": "{\n  \"name\": \"Ada Lovelace\"\n}",
        "auth": { "type": "bearer", "token": "{{token}}" },
        "insecure": false, "timeout": 30 } ] }
  ],
  "environments": [
    { "name": "local", "active": true,
      "vars": [ { "key": "baseUrl", "value": "http://127.0.0.1:8080", "enabled": true } ] }
  ],
  "history": [ { "ts": 1798244400, "method": "GET", "url": "http://127.0.0.1:8080/users",
                 "status": 200, "ok": true, "ms": 1.2, "size": 70 } ]
}
```

## Tests

```sh
python3 -m pytest tests/cpostman -q            # 41 tests, zero external network
python3 -m unittest discover -s tests/cpostman -t tests/cpostman -p 'test_*.py'
```

The suite builds the binary (skip with `CPOSTMAN_SKIP_BUILD=1`), checks
`--help` / `--version` / `--selftest` (36 built-in checks) and the release
binary, exercises URL parsing, curl snippets and all request options against
an ephemeral loopback HTTP server (GET/POST/PUT/PATCH/DELETE/HEAD, JSON /
form / raw bodies, Bearer / Basic / API-key auth, redirects, 404/500, plain
text, pretty vs raw output), the workspace CLI (collections, environments,
history), negative cases (refused connection, 1 s timeout on a slow route,
undefined variable, malformed headers/query, unsupported method/scheme/bad
port, missing/invalid workspace, unknown env/collection) and — on macOS — the
SDL3 studio (PNG screenshot at 1280×800 and the real window title via System
Events). See [tests/cpostman/README.md](../../tests/cpostman/README.md).

## Benchmark

Measured on this Apple Silicon MacBook Pro (arm64, macOS 27.2.1) with the C+
0.4.0-alpha release build; full method and caveats in
[benchmarks/cpostman/results.md](../../benchmarks/cpostman/results.md).

| Measurement | cpostman | Baseline |
| --- | ---: | ---: |
| End-to-end `send --json` (process + HTTP + pretty JSON output), median of 11 | **28.14 ms** (35.5 req/s) | `curl -s -o /dev/null` 15.53 ms (64.4 req/s) — **1.81x slower** |
| In-process URL parse (CPU time, best of 5) | **407 ns/op** (2.46M ops/s) | — |
| In-process JSON parse + pretty-print (150 B API payload) | **13.2 µs/op** (76k ops/s) | — |
| In-process request resolve (templates, query merge, bearer auth, headers) | **4.7 µs/op** (213k ops/s) | — |
| In-process curl snippet build | **5.1 µs/op** (195k ops/s) | — |
| `--selftest` (36 built-in checks), median | 37.7 ms | — |
| Release binary size | 220,824 bytes (215.6 KiB) | — |

Run `python3 benchmarks/cpostman/bench.py --write` to regenerate the table.
The micro-benchmarks use process CPU time (`CLOCK_PROCESS_CPUTIME_ID`) so
other jobs on the shared Mac do not inflate them; the end-to-end row is
wall-clock and is the quietest of 3 attempts.

## Compatibility and coverage (honest gaps)

| Area | Status | Notes |
| --- | --- | --- |
| HTTP methods (GET/POST/PUT/PATCH/DELETE/HEAD/OPTIONS) | ✅ supported | other verbs are rejected with a clear error |
| Query params + URL encoding | ✅ supported | merged with URL query, RFC 3986 encoding, `+`/`%XX` decoding |
| Headers | ✅ supported | repeatable; duplicate names are allowed |
| Body: none / JSON / form / raw | ✅ supported | no multipart/form-data or binary file upload |
| Auth: Bearer, Basic, API key (header/query) | ✅ supported | no OAuth2 flow, Digest, NTLM, AWS SigV4 or request signing |
| `{{variable}}` environments | ✅ supported | plain string substitution (no scripting / dynamic functions) |
| Collections + environments in JSON | ✅ supported | one workspace file; no multi-workspace browser or sync |
| Response viewer (status, headers, body, timing, size) | ✅ supported | JSON pretty-print only — XML/HTML are shown raw |
| History | ✅ supported (last 50) | stored in the workspace; no per-collection history |
| curl code export | ✅ supported | only curl is exported (no Python/JS/Go snippets) |
| TLS certificate skip | ✅ supported | via libcurl `SSL_VERIFYPEER`/`SSL_VERIFYHOST` off; no custom CA/client-cert UI |
| Redirects | ✅ followed (max 5) | redirect history is not shown separately |
| Cookies | ❌ not implemented | no cookie jar / cookie editor |
| Response compression | ❌ not requested | libcurl default (no `Accept-Encoding`) |
| GraphQL / gRPC / WebSocket | ❌ not implemented | HTTP/1.1 + HTTP/2 (via libcurl) only |
| Tests/scripts/pre-request hooks | ❌ not implemented | postman-style scripting is out of scope |
| Linux build | ✅ documented (`build.sh` + apt packages) | verified on macOS arm64 here; Linux path is the same source/build script |
| Windows | ⚠️ unverified | requires Windows `c+.exe` plus SDL3/libcurl via vcpkg — see [build.ps1](build.ps1) |

## Implementation notes

- **Transport** — direct `libcurl` easy interface (the same engine behind the
  roadmap's `ccurl` layer; ccurl was still in progress on another branch when
  this app was built, so `cpostman` links libcurl directly and keeps its own
  `ResolvedReq` → `http_execute()` boundary). Redirects, timeouts, TLS
  verification control, upload/download counters and total timing come from
  libcurl.
- **JSON** — a self-contained DOM (`json_parse`, `json_write_into`) with
  `\uXXXX` + surrogate-pair escapes, nesting limit 64, error messages, a
  pretty printer and compact writer. Used for the workspace, `--json` output
  and response pretty-printing.
- **Request resolution** — `request_resolve()` is a pure function of
  `(Request, environment vars)` → `ResolvedReq`: it substitutes templates,
  merges and encodes the query, adds auth/content-type headers and validates
  the method and URL. The curl snippet is generated from the same resolved
  request the transport sends, so the exported command matches the wire
  request.
- **GUI** — SDL3 window + renderer through the shared `stdlib/gfx_sdl3.hp`
  helpers; keyboard input via `SDL_EVENT_TEXT_INPUT`; `--shot` captures the
  rendered frame with `SDL_RenderReadPixels` + `SDL_SavePNG` (retrying until
  the compositor returns a non-blank frame).
- **Release binary** — `apps/cpostman/dist/cpostman-macos-arm64` (C+ 0.4.0-alpha
  `--release`).
