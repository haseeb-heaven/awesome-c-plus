# ccurl — HTTP/1.1 client library and CLI in Modern C+

`ccurl` is a from-scratch HTTP/1.1 client written in
[Modern C+](https://github.com/haseeb-heaven/c-plus): POSIX sockets for
transport, **OpenSSL** for TLS 1.2/1.3 and **zlib** for gzip/deflate. It is
**not** a wrapper around libcurl — the request builder, response parser,
chunked codec, cookie jar, redirect engine, multipart encoder and connection
reuse are all implemented in `src/ccurl_lib.cp`.

It ships as:

- **`ccurl`** — a curl-like command line client (`-X -H -d -o -L -I -s ...`).
- **`libccurl`** — a C-ABI library (`src/ccurl.hp` + `src/ccurl_lib.cp`) with a
  session handle that owns one keep-alive connection and one cookie jar.
- **`ccurl-libclient`** — a small program that uses the library API directly,
  proving the library works without the CLI layer.

![ccurl terminal session](../../docs/screenshots/ccurl/session.png)

## Why C+

- **Native speed, no libcurl:** a release build is ~185 KB, links only OpenSSL
  and zlib, and starts in a few milliseconds.
- **Modern C+ safety:** `.cp`/`.hp` sources built in C+ safe mode (no
  `--legacy-c`); C+ nullability diagnostics are honoured on every pointer in
  both the CLI and the library.
- **Deterministic cleanup:** every buffer, connection, TLS context and cookie
  jar has an explicit owner and a single teardown path.
- **C ABI:** the library header is plain C, so it can be called from C, C+ or
  any FFI language.

## Layout

| File | Purpose |
| --- | --- |
| `src/ccurl.hp` | Public library API: options, response, session, helpers |
| `src/ccurl_lib.cp` | HTTP/1.1 engine: sockets, TLS, framing, cookies, redirects, selftest |
| `src/ccurl.cp` | CLI: flag parser, output modes, progress meter, write-out |
| `src/libclient.cp` | Library demo client built against `ccurl.hp` |
| `build.sh` / `build.ps1` | macOS+Linux build / Windows notice |
| `dist/ccurl-macos-arm64` | Release binary (built with `--release`) |

## Build

Requires: C+ 0.4.0-alpha (`c+` on `PATH` or `$CPLUS`), OpenSSL headers and
libraries, zlib headers and library.

### macOS (Homebrew)

```sh
brew install openssl@3 zlib          # if not already present
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
cd apps/ccurl
./build.sh                           # or ./build.sh --debug
./bin/ccurl --version
```

`build.sh` discovers OpenSSL through `pkg-config` and falls back to the
Homebrew prefixes (`/opt/homebrew/opt/openssl@3`, `/usr/local/opt/openssl@3`,
`/usr`, ...). It builds `bin/ccurl` and `bin/ccurl-libclient`, and on a release
build copies `dist/ccurl-<os>-<arch>` (here `ccurl-macos-arm64`).

### Linux

```sh
sudo apt-get install -y build-essential pkg-config libssl-dev zlib1g-dev   # Debian/Ubuntu
# or: sudo dnf install gcc pkgconf openssl-devel zlib-devel               # Fedora
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
cd apps/ccurl && ./build.sh
```

The same `build.sh` is used; it produces `dist/ccurl-linux-x86_64` (or
`linux-arm64`). The repository's `scripts/build-all.sh ccurl` uses it
unchanged.

### Windows

**Not supported yet.** `build.ps1` prints the reason and exits non-zero: the
transport layer uses POSIX sockets (`getaddrinfo`, `poll`, `fcntl`) and the C+
Windows SDK does not ship OpenSSL/zlib libraries that this build expects. A
Winsock port would need a socket abstraction and prebuilt OpenSSL/zlib for
MSVC; see `build.ps1` for details. All non-transport logic (URL parsing,
chunked decoder, cookie jar, multipart, selftest) is portable C.

## CLI usage

```text
ccurl [options...] <url> [url...]
```

| Flag | Meaning |
| --- | --- |
| `-X, --request <method>` | HTTP method (`GET POST PUT DELETE PATCH OPTIONS HEAD`) |
| `-H, --header <line>` | Extra header; repeatable. `Name;` suppresses an automatic header |
| `-d, --data <data>` | Request body; `@file` reads a file (newlines stripped); repeatable, joined with `&` |
| `--data-binary <data>` | Like `-d` but keeps bytes exactly; `@file` supported |
| `--data-urlencode <spec>` | `name=value`, `name@file`, `@file` or raw text — value is URL-encoded |
| `-F, --form <name=value>` | Multipart part; `name=@file` uploads, `name=<file` sends content, `;type=mime` overrides |
| `-T, --upload-file <file>` | PUT a file as the body (URL ending in `/` gets the base name appended) |
| `-o, --output <file>` | Write output to a file |
| `-O, --remote-name` | Output file name taken from the URL's last path segment |
| `--output-dir <dir>` | Directory for `-o` / `-O` files |
| `-I, --head` | HEAD request, print response headers |
| `-i, --include` | Prepend response headers to the output |
| `-D, --dump-header <file>` | Write response headers to a file |
| `-L, --location` | Follow 301/302/303/307/308 redirects |
| `--max-redirs <n>` | Redirect cap (default 20) |
| `-b, --cookie <str\|file>` | `a=b; c=d` inline, otherwise a Netscape cookie file |
| `-c, --cookie-jar <file>` | Save the cookie jar after the transfer |
| `-A, --user-agent <name>` | User-Agent header |
| `-e, --referer <url>` | Referer header |
| `-u, --user <user:pass>` | Basic authentication (also `http://user:pass@host/`) |
| `-m, --max-time <s>` | Overall transfer timeout in seconds (fractions allowed) |
| `--connect-timeout <s>` | TCP + TLS connect timeout in seconds |
| `--compressed` | Send `Accept-Encoding: gzip, deflate` and decode the response |
| `-k, --insecure` | Skip TLS certificate and hostname verification |
| `--cacert <file>` | Verify the peer against this PEM CA bundle |
| `-f, --fail` | HTTP >= 400 becomes exit 22 (no body written) |
| `--fail-with-body` | Exit 22 but still write the body |
| `-s, --silent` | No progress meter, no error messages |
| `-S, --show-error` | Show errors even with `-s` |
| `-v, --verbose` | Trace `*`, `>`, `<` lines (connect, request, response) to stderr |
| `-w, --write-out <fmt>` | Print variables after the transfer (see below) |
| `--chunked` | Send the request body with `Transfer-Encoding: chunked` |
| `--http1.1` | Accepted for curl compatibility (HTTP/1.1 is the only protocol) |
| `--no-keepalive` | Open a fresh connection for every request |
| `--progress` | Force the progress meter even when stderr is not a TTY |
| `-#, --progress-bar` | Simple bar meter |
| `-h, --help`, `-V, --version`, `--selftest` | Help, version, built-in unit checks |

Short flags can be clustered (`-sSL`, `-kI`). Values can be attached (`-oout`
`-XPOST`) or separate.

### Examples

```sh
# Simple GET, headers included
./bin/ccurl -i https://example.com/

# Follow redirects into a file, with a timing summary
./bin/ccurl -L -o page.html -w 'HTTP %{http_code} %{size_download} B in %{time_total}s\n' https://example.com/

# JSON POST
./bin/ccurl -X POST -H 'Content-Type: application/json' -d '{"name":"ccurl"}' https://api.example.com/items

# Form body from files, URL-encoded
./bin/ccurl --data-urlencode 'q=hello world' --data-urlencode 'note@note.txt' https://example.com/search

# Multipart upload
./bin/ccurl -F name=ccurl -F avatar=@photo.png -F meta=@meta.json\;type=application/json https://example.com/upload

# Chunked upload
./bin/ccurl --chunked -T big.bin https://example.com/blob

# Cookies persisted between runs
./bin/ccurl -c jar.txt -L https://example.com/login
./bin/ccurl -b jar.txt https://example.com/account

# Basic auth + fail on HTTP errors
./bin/ccurl -f -u user:pass https://example.com/admin

# Compressed download with progress meter
./bin/ccurl --compressed --progress -o data.bin https://example.com/data.bin
```

### Write-out variables

`%{http_code}`, `%{http_version}`, `%{size_download}`, `%{size_header}`,
`%{size_request}`, `%{time_total}`, `%{time_connect}`, `%{time_appconnect}`,
`%{time_starttransfer}`, `%{speed_download}`, `%{num_redirects}`,
`%{url_effective}`, `%{content_type}`, `%{remote_ip}`, `%{remote_port}`,
`%{method}`, `%{redirect_url}`, `%{reused}`. Escapes: `\n`, `\r`, `\t`, `\\`, `%%`.

### Exit codes (curl-compatible numbering)

| Code | Meaning |
| --- | --- |
| 0 | success |
| 1 | unsupported protocol (only `http` and `https`) |
| 3 | malformed URL |
| 6 | could not resolve host |
| 7 | failed to connect |
| 18 | transfer closed with outstanding data |
| 22 | HTTP error with `-f` / `--fail-with-body` |
| 23 | write error (output file) |
| 26 | read error (local data / upload file) |
| 28 | timeout (`-m` / `--connect-timeout`) |
| 35 | TLS connect/handshake error |
| 47 | too many redirects |
| 48 | unknown option / usage error |
| 52 | empty reply from server |
| 55 | send failure |
| 56 | receive failure / malformed response |
| 60 | peer certificate or hostname verification failed |
| 61 | bad content encoding (e.g. corrupt gzip) |
| 77 | CA certificate bundle problem |

## Library usage

```c
#include "ccurl.hp"

int main(void) {
    ccurl_opts opts;
    ccurl_response resp;
    ccurl_session *s = ccurl_session_new();

    ccurl_opts_init(&opts);
    opts.follow_redirects = 1;
    opts.compressed = 1;
    ccurl_opts_add_header(&opts, "Accept: application/json");

    ccurl_response_init(&resp);
    int rc = ccurl_perform(s, &opts, "https://example.com/", &resp);
    if (rc == CCURL_OK) {
        printf("HTTP %d, %zu bytes\n", resp.status, resp.body_len);
        fwrite(resp.body, 1, resp.body_len, stdout);
    }

    ccurl_response_free(&resp);
    ccurl_session_free(s);
    ccurl_opts_free(&opts);
    return rc;
}
```

Build a program against the library the same way `build.sh` builds
`ccurl-libclient`: compile your `.cp` together with `src/ccurl_lib.cp`,
`-I apps/ccurl/src`, and link OpenSSL + zlib:

```sh
c+ build mytool.cp ../ccurl/src/ccurl_lib.cp --release --sanitize=none \
   -I ../ccurl/src $(pkg-config --cflags --libs openssl) -lz -o mytool
```

`ccurl-libclient` itself demonstrates the API:

```sh
./bin/ccurl-libclient -X POST -d 'lib=1' -L https://example.com/echo
```

Session behaviour: one session owns one reusable keep-alive connection (keyed
by host, port, TLS mode, verification setting) and one cookie jar. Calling
`ccurl_perform` again on the same session with the same host reuses the TCP/TLS
connection, carries cookies from earlier responses, and automatically
reconnects once if the server closed an idle keep-alive connection.

## Feature matrix

| Feature | Status | Notes |
| --- | --- | --- |
| HTTP/1.1 request/response | ✅ | request line, headers, status line, response headers |
| HTTP/1.0 responses | ✅ | keep-alive honoured when present, else close-delimited |
| Methods: GET/POST/PUT/DELETE/PATCH/OPTIONS/HEAD | ✅ | any `-X` token accepted |
| Custom headers / header override / suppression | ✅ | `-H 'Name;'` removes an automatic header; CR/LF rejected |
| User-Agent, Referer, Basic auth (flag + URL userinfo) | ✅ | `Authorization: Basic` |
| Request body (`-d`, `--data-binary`, `@file`) | ✅ | multiple `-d` joined with `&` |
| URL-encoded data (`--data-urlencode`) | ✅ | `name=value`, `name@file`, `@file`, text |
| File upload (`-T`, `-F name=@file`, `-F name=<file`) | ✅ | PUT and multipart/form-data; file content-type guessed |
| Chunked request bodies | ✅ | `--chunked` or `Transfer-Encoding: chunked` header |
| Chunked response bodies + trailers | ✅ | chunk extensions ignored; trailers consumed |
| Content-Length and close-delimited bodies | ✅ | premature EOF → exit 18 |
| 1xx interim responses (100 Continue) | ✅ | skipped; final response is reported |
| Redirects: 301/302/303/307/308 | ✅ | 303 and 301/302-POST switch to GET; 307/308 replay body; relative + absolute `Location`; loop cap (`--max-redirs`) |
| Cross-host redirect credential drop | ✅ | `Authorization` is not forwarded to another host |
| Cookies: in-memory jar, `Set-Cookie`, `-b`/`-c` | ✅ | domain/path/secure/expiry/Max-Age; Netscape file format |
| Cookies: HTTPS-only (`Secure`) | ✅ | withheld on http, sent on https |
| Timeouts: overall (`-m`), connect (`--connect-timeout`) | ✅ | poll-driven deadline; exit 28 |
| HTTPS (TLS 1.2/1.3) | ✅ | OpenSSL; system trust store or `--cacert`; `-k` disables verification |
| Hostname / IP SAN verification | ✅ | `SSL_set1_host` for DNS names, `X509_VERIFY_PARAM_set1_ip_asc` for IP literals |
| gzip / deflate decoding (`--compressed`) | ✅ | zlib; zlib-wrapped and raw deflate; corrupt data → exit 61 |
| Connection reuse (keep-alive) | ✅ | across URLs in one session; stale connection retried once |
| Progress meter (`--progress`, `-#`, TTY auto) | ✅ | curl-like totals line and bar mode |
| Write-out (`-w`) | ✅ | 18 variables, escapes |
| Verbose trace (`-v`) | ✅ | `*` connect/TLS, `>` request, `<` response |
| Output: `-o`, `-O`, `--output-dir`, `-i`, `-I`, `-D` | ✅ | `-O` uses last path segment, query stripped |
| `-f` / `--fail-with-body` | ✅ | exit 22; body suppressed unless `--fail-with-body` |
| Multiple URLs per invocation | ✅ | sequential, session connection + cookie jar shared (max 256) |
| IPv6 literals (`http://[::1]:8080/`) | ✅ | brackets stripped for connect, restored in `Host` |
| HTTP/2, HTTP/3 | ❌ | **not implemented** — HTTP/1.1 only, no ALPN/h2 framing |
| Brotli (`br`) / zstd encoding | ❌ | not implemented; only gzip and deflate |
| Proxy support (`-x`, `--proxy`, `CONNECT`) | ❌ | not implemented; connections go direct |
| TLS client certificates (`--cert`, `--key`) | ❌ | not implemented |
| `--resolve` / custom DNS | ❌ | uses `getaddrinfo` only |
| Resume / range requests (`-C`, `-r`) | ❌ | not implemented |
| Rate limiting (`--limit-rate`) | ❌ | not implemented |
| Streaming output for unbounded responses | ⚠️ | response body (and request body) is buffered in memory before writing |
| Multipart streaming | ⚠️ | each file part is read fully into memory |
| Parallel transfers (`--parallel`, `-Z`) | ❌ | one connection per session, sequential URLs |
| Unix domain sockets (`--unix-socket`) | ❌ | not implemented |
| Cookie SameSite / Public Suffix List | ⚠️ | parsed as plain domain cookies; `SameSite` is ignored |
| Multi-member gzip (concatenated members) | ⚠️ | only the first gzip member is decoded |
| Windows support | ❌ | POSIX sockets + OpenSSL/zlib; see `build.ps1` |

## Compatibility matrix vs curl

| Area | curl | ccurl | Notes |
| --- | --- | --- | --- |
| `-X -H -d -o -L -I -s -S -v -f -k -u -A -e -b -c -T -F -m -w -O -i -D` | ✅ | ✅ | same spelling and rough semantics |
| `--compressed` (gzip, deflate) | ✅ | ✅ | no `br`/`zstd` |
| `--data-binary`, `--data-urlencode` | ✅ | ✅ | |
| `--max-time`, `--connect-timeout` | ✅ | ✅ | seconds, fractions allowed |
| `--cacert`, `--insecure` | ✅ | ✅ | |
| `--fail`, `--fail-with-body` | ✅ | ✅ | |
| `--max-redirs` | ✅ | ✅ | default 20 (curl: 50) |
| `--chunked` | ✅ | ✅ | request bodies |
| `--no-keepalive`, `--progress`, `--progress-bar` | ✅ | ✅ | |
| curl's exit-code numbering | ✅ | ✅ | same numbers for the supported codes |
| `-x/--proxy`, `--http2`, `--http3`, `--cert/--key`, `--resolve`, `-r/--range`, `--limit-rate`, `--parallel`, `--unix-socket`, `-F` streaming | ✅ | ❌ | out of scope, reported above |

## Testing

```sh
python3 -m unittest tests/ccurl/test_ccurl.py -v
# or through the repo runner:
scripts/test-all.sh ccurl
```

**108 tests** (Python `unittest`, zero external network) run against a local
HTTP/1.1 server and a local TLS server (`tests/ccurl/http_test_server.py`):

- **Unit (in-binary):** `ccurl --selftest` — 68 checks covering URL parsing,
  redirect resolution, base64/percent-encoding, gzip/deflate round-trips,
  header/status parsing, cookie rules + jar round-trip, multipart options,
  request serialization (Content-Length vs chunked, headers), HTTP date
  parsing, write-out formatting.
- **Flag / CLI surface:** `--help`, `--version`, clustering, unknown options,
  invalid values, CRLF header injection.
- **HTTP/1.1 behaviour:** GET, HEAD, all methods, headers, chunked responses,
  100 Continue, close-delimited and Content-Length bodies, large (512 KiB)
  download integrity, keep-alive reuse (`X-Conn-Id`), reconnect after
  `Connection: close`.
- **Request bodies:** `-d`, multiple `-d` join, `-d @file`, `--data-binary`,
  `--data-urlencode`, `-T` PUT, multipart (literal, file, `<file`, `;type`),
  chunked request bodies.
- **Redirects:** chains, absolute Location, loop cap (exit 47), 307 method
  preservation, 303 and 302→GET, cross-host auth drop.
- **Cookies:** inline string, jar save/load, session sharing across URLs,
  `Secure` cookie withheld on http.
- **Compression:** gzip, zlib deflate, raw deflate, decoded size, corrupt gzip
  → exit 61, passthrough when uncompressed, raw body without `--compressed`.
- **Output & formatting:** `-o`, `-O`, `--output-dir`, `-D`, `-i`, `-I`,
  `-w` variables, `-f`, `--fail-with-body`, `-s`, `-sS`, `-v`, `--progress`,
  `-#`.
- **HTTPS (real TLS handshake):** `-k`, `--cacert` with IP SAN and DNS SAN,
  hostname mismatch → exit 60, missing CA → exit 77, TLS 1.1+ version trace,
  redirects/compression/chunked/cookies/keep-alive over TLS, timeout over TLS.
- **Negative:** bad URL (3), unsupported scheme (1), unknown host (6),
  connection refused (7), missing data/upload file (26), unwritable output
  (23), timeout (28), invalid form spec, invalid `-m`, missing CA bundle (77).
- **Library:** `ccurl-libclient` GET/POST/redirect/compressed flow and error
  exit codes (proves `ccurl.hp` + `ccurl_lib.cp` without the CLI).

## Benchmark

`benchmarks/ccurl/bench.py` measures ccurl against the system `curl` (8.7.1,
the standard Unix download tool) over the local test server. Numbers measured
on this Apple Silicon MacBook Pro (arm64, macOS 27.2.0, 8 CPUs), median of 11
runs after warm-ups:

| Workload | ccurl (C+) | curl (baseline) | ccurl / curl |
| --- | --- | --- | --- |
| Single request `/hello`, one CLI invocation (median) | **15.5 ms** | 17.4 ms | 0.89x |
| Keep-alive batch, 100 requests in one process | **36.8 ms** (0.37 ms/req) | 51.0 ms (0.51 ms/req) | 0.72x |
| Download 16 MiB plain body | 29.9 ms, 534 MB/s | **28.2 ms**, 567 MB/s | 1.06x (slower) |
| Gzip decode 4 MiB (`--compressed`) | 91.5 ms, 44 MB/s | **56.3 ms**, 71 MB/s | 1.62x (slower) |
| HTTPS `/hello`, one CLI invocation (median, `-k`) | **23.8 ms** | 55.6 ms | 0.43x |

Full table, method and caveats: [benchmarks/ccurl/results.md](../../benchmarks/ccurl/results.md).

**Honest reading:** system `curl` on this machine is an **x86_64** binary
running under Rosetta 2 with the SecureTransport backend, while ccurl is a
native arm64 OpenSSL build, so the start-up-heavy rows (single request, HTTPS)
flatter ccurl. On the two steady-state data rows the comparison is like-for-
like codec work: ccurl is **slower** than zlib via curl on gzip decoding
(1.62x) and slightly slower on a large plain download (1.06x), while
keep-alive request throughput is ahead (0.72x time).

Reproduce:

```sh
cd apps/ccurl && ./build.sh
cd ../.. && python3 benchmarks/ccurl/bench.py --runs 11 --write
```

## Screenshots

![ccurl terminal session](../../docs/screenshots/ccurl/session.png)

`docs/screenshots/ccurl/session.png` — a real session: version, selftest
(68 checks), `-i` headers, redirect chain with `-w`, JSON POST,
`--compressed --progress`, cookie jar round-trip, and a verbose TLS 1.3
handshake.
