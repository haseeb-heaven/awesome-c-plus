# ccurl tests

End-to-end tests for `ccurl` — the HTTP/1.1 client library and CLI written in
Modern C+. The suite starts a local HTTP/1.1 server and a local TLS server
(self-signed certificate generated with `openssl req`), then drives the built
binary as a subprocess. No external network is used.

```sh
python3 -m unittest tests/ccurl/test_ccurl.py -v
# or through the repository runner:
scripts/test-all.sh ccurl
```

The tests build `apps/ccurl` via `build.sh` if `bin/ccurl` or
`bin/ccurl-libclient` is missing. Requirements: Python 3 (stdlib only) and the
`openssl` CLI on `PATH` (for the TLS test certificate).

Files:

- `http_test_server.py` — the local HTTP + HTTPS fixture server
  (`/hello`, `/echo`, `/echo-body`, `/chunked`, `/chunked-request`,
  `/redirect/<n>`, `/redirect-abs`, `/redirect-loop`, `/redirect-307`,
  `/redirect-303`, `/redirect-302-post`, `/redirect-cross`, `/cookies/set`,
  `/cookies/secure`, `/cookies/echo`, `/gzip`, `/gzip-large`, `/deflate`,
  `/deflate-raw`, `/bad-gzip`, `/slow`, `/status/<code>`, `/large`, `/head`,
  `/conn-id`, `/close`, `/no-length`, `/auth`, `/interim`). Usable standalone:
  `python3 tests/ccurl/http_test_server.py` (HTTP) or `--https`.
- `test_ccurl.py` — 108 tests:

  - **Unit (in-binary):** `--selftest` (68 checks: URL parse/resolve, base64,
    percent-encoding, gzip/deflate, header/status parsing, cookie rules and
    jar round-trip, multipart options, request serialization, HTTP dates,
    write-out formatting).
  - **CLI surface:** `--help`, `--version`, `--selftest -v`, clustered short
    flags, unknown options, missing values, CRLF header injection rejection.
  - **HTTP/1.1:** GET, HEAD, OPTIONS/PATCH/PUT/DELETE, custom/overridden/
    suppressed headers, User-Agent, Referer, chunked responses + trailers,
    100 Continue skipping, close-delimited bodies, 512 KiB integrity,
    keep-alive reuse (`X-Conn-Id`) and reconnect after `Connection: close`.
  - **Request bodies:** `-d`, multiple `-d` joined with `&`, `-d @file`
    newline stripping, `--data-binary @file`, `--data-urlencode`
    (value/file/raw), `-T` upload (PUT, binary round-trip, trailing-slash name
    append), multipart (`-F` literal/file/`<file`/`;type`).
  - **Chunked requests:** `--chunked` and a `Transfer-Encoding: chunked`
    header both produce a chunked body that the server reassembles.
  - **Redirects:** chains, `num_redirects`, absolute Location, loop/limit
    (exit 47), 307 body preservation, 303 and 302→GET, cross-host
    `Authorization` drop.
  - **Cookies:** `-b` inline, jar save/load (Netscape format), sharing across
    two URLs in one run, `Secure` cookies withheld over http.
  - **Compression:** gzip, zlib deflate, raw deflate, decoded
    `size_download`, corrupt gzip (exit 61), plain passthrough, raw body
    without `--compressed`.
  - **Output/formatting:** `-o`, `-O`, `--output-dir`, `-D`, `-i`, `-I`,
    `-w` variables, `-f`, `--fail-with-body`, `-s`, `-sS`, `-v` trace,
    `--progress`, `-#`, silent mode.
  - **HTTPS:** `-k`, `--cacert` (IP and DNS SAN), verification failure
    (exit 60), wrong hostname, missing CA (exit 77), TLS version trace,
    redirects/compression/chunked/cookies/keep-alive/upload/timeout over TLS.
  - **Negative:** malformed URL (3), ftp scheme (1), unknown host (6),
    connection refused (7), missing data/upload file (26), unwritable output
    (23), timeout (28), invalid form spec, invalid `-m`.
  - **Library:** `ccurl-libclient` exercises `ccurl.hp` + `ccurl_lib.cp`
    directly (GET, POST + redirect + compressed, error codes).
