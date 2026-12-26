# cnginx — HTTP/1.1 server and reverse proxy in Modern C+

An nginx-style web server and reverse proxy written from scratch in Modern C+:
a nginx-like configuration language, static file serving with MIME types,
ETag/Last-Modified conditionals, byte ranges, gzip compression, directory index
and autoindex, virtual hosts, a reverse proxy with upstream pools and failover,
TLS via the OpenSSL C ABI, a poll(2) event loop per worker thread, structured
access logs and a stub status page.

| Static, gzip, ranges, status, access log | Reverse proxy, autoindex, TLS 1.3 |
| --- | --- |
| ![terminal session](../../docs/screenshots/cnginx/terminal.png) | ![proxy and TLS session](../../docs/screenshots/cnginx/proxy-tls.png) |

## Why C+

The server is a single ~3,600-line `.cp` translation unit compiled by the C+
compiler (`c+ build --release`) into a 188 KB native binary linked only to
system zlib and OpenSSL.
The C+ compiler's default safe mode enforced the memory rules at compile time:
nullability, bounds, checked FFI returns and no `(T*)0` casts. The result is a
complete HTTP server in one file with no external HTTP library.

## Build and run

Requirements: C+ 0.3.3-alpha (`c+` on `PATH` or in `~/.capy/work/cplus-sdk/bin`),
OpenSSL 3 headers and libraries, zlib.

```bash
cd apps/cnginx
./build.sh                                   # -> bin/cnginx, dist/cnginx-macos-arm64
./bin/cnginx --selftest                      # 74 internal checks
./bin/cnginx -t -c examples/nginx.conf -p .  # validate a config
./run.sh                                     # runs examples/nginx.conf on :8080
```

Quick mode (no config file):

```bash
./bin/cnginx --listen 127.0.0.1:8080 --root ./examples/html --access-log stdout
```

* **macOS arm64** — supported; `./build.sh` links OpenSSL via `pkg-config` or
  falls back to `/opt/homebrew/opt/openssl@3` (or `openssl`). The release
  binary is left at `dist/cnginx-macos-arm64`.
* **Linux x86_64 / aarch64** — supported by the same `build.sh`; install
  `pkg-config libssl-dev zlib1g-dev`, put `c+` on `PATH`, then `./build.sh`.
  `--selftest` and the test suite are POSIX-only and run unchanged.
* **Windows** — **not supported natively**: the server relies on POSIX sockets,
  `poll(2)`, pthreads, `glob(3)`, POSIX regex and the OpenSSL ABI.
  `build.ps1` says so and exits non-zero. Use **WSL2**: the Linux build path
  works there with `libssl-dev` + `zlib1g-dev`.

## CLI

```
cnginx [-c FILE] [-p PREFIX] [-t] [-g "directive;"] [--workers N]
       [--listen ADDR:PORT] [--root DIR] [--gzip on|off] [--access-log PATH]
       [--verbose] [--selftest] [--version] [--help]
```

| Flag | Meaning |
| --- | --- |
| `-c, --config FILE` | configuration file (default: `./cnginx.conf`, `./conf/nginx.conf`, `PREFIX/conf/nginx.conf`) |
| `-p, --prefix DIR` | prefix for relative paths: `root`, `access_log`, `ssl_certificate*`, `include` |
| `-t, --test-config` | parse + validate the config (including certificate loading) and exit |
| `-g "directive;"` | append a global directive, e.g. `-g "worker_processes 4;"` |
| `--workers N` | override `worker_processes` |
| `--listen ADDR:PORT` | quick mode: listen address (with `--root`) |
| `--root DIR` | quick mode: document root |
| `--gzip on\|off` | quick mode: toggle gzip (default on) |
| `--access-log PATH` | override access log target (`path`, `stdout`, `stderr`, `off`) |
| `--selftest` | run the built-in self test and exit (0 = pass) |
| `-v, --version`, `-h, --help` | version / help |

The server runs in the foreground and logs lifecycle lines to stderr
(`cnginx: listening on …`, `cnginx: N workers started`, `cnginx: shutdown`).

## Configuration

nginx-style syntax: `directive arg ...;`, nested `block { ... }`, `#` comments,
quoted strings, `k`/`m` size suffixes, `ms`/`s`/`m`/`h` durations, and `include`
(with shell-style globs).

```nginx
worker_processes auto;
events { worker_connections 256; }

http {
  gzip on; gzip_min_length 256; gzip_level 6;
  gzip_types text/plain text/css application/json application/javascript;
  access_log logs/access.log;
  keepalive_timeout 15s;
  client_max_body_size 1m;
  proxy_connect_timeout 2s;
  proxy_read_timeout 10s;

  upstream app_backend {
    server 127.0.0.1:9000;
    server 127.0.0.1:9001 weight=2;
  }

  server {
    listen 127.0.0.1:8080 default_server;
    server_name example.local *.example.local;
    root examples/html;
    index index.html;
    add_header X-Powered-By cnginx;

    location /api/ {
      proxy_pass http://app_backend/;          # /api/users -> /users
      proxy_set_header X-From cnginx;
    }
    location /static/ { root examples/html; autoindex on; }
    location ~ \.php$ { proxy_pass http://127.0.0.1:9000/fpm; }
    location = /nginx_status { stub_status; }
  }

  server {                                     # HTTPS (see examples/nginx-tls.conf)
    listen 127.0.0.1:8443 ssl;
    root examples/html;
    ssl_certificate examples/conf/cert.pem;
    ssl_certificate_key examples/conf/key.pem;
  }
}
```

### Directives

| Context | Directive | Behaviour |
| --- | --- | --- |
| main | `worker_processes auto\|N` | worker threads (default: `min(4, CPUs)`) |
| main | `events { worker_connections N; }` | connections per worker (1–256) |
| main | `error_log`, `pid`, `user`, `daemon`, `master_process`, `worker_rlimit_nofile` | accepted for compatibility (foreground only) |
| http | `gzip on\|off`, `gzip_min_length`, `gzip_level 1-9`, `gzip_types ...` | response compression (type list supports `text/*` style wildcards) |
| http | `root`, `index`, `access_log path\|stdout\|stderr\|off`, `autoindex` | inherited by servers and locations |
| http | `client_max_body_size`, `keepalive_timeout`, `proxy_connect_timeout`, `proxy_read_timeout` | limits and timeouts |
| http | `upstream NAME { server host:port [weight=N]; }` | weighted round-robin peer pool with failover |
| http | `sendfile`, `tcp_nopush`, `tcp_nodelay`, `server_tokens`, `types_hash_max_size`, `default_type` | accepted for compatibility |
| server | `listen [addr:]port [ssl] [default_server] [backlog=N]` | multiple listeners per server; `0.0.0.0` / `*` bind all IPv4 |
| server | `server_name` | exact, `*.domain` (subdomains) and `.domain` (apex + subdomains); case-insensitive |
| server | `root`, `index`, `autoindex`, `add_header Name Value` | inherited by locations |
| server | `ssl_certificate`, `ssl_certificate_key` | PEM chain + key (validated at load) |
| server | `gzip*`, `access_log`, `keepalive_timeout`, `client_max_body_size` | per-vhost override |
| location | `location [= \| ~ \| ~* \| ^~] /path` | exact, longest prefix (with `/` boundary), POSIX ERE regex (first match) |
| location | `root`, `index`, `autoindex`, `gzip`, `client_max_body_size`, `add_header` | per-location overrides |
| location | `proxy_pass http://host[:port][/uri]` or `http://upstream[/uri]` | reverse proxy; a URI in `proxy_pass` replaces the matched location prefix |
| location | `proxy_set_header Name Value` | add or override a forwarded request header (including `Host`) |
| location | `stub_status` | plain-text counters page |

## HTTP behaviour

| Area | Implemented |
| --- | --- |
| Protocol | HTTP/1.1 and HTTP/1.0; keep-alive (default on 1.1, opt-in on 1.0), pipelined requests, `Connection: close` |
| Request bodies | `Content-Length` and `Transfer-Encoding: chunked` (decoded, trailers read); per-server/per-location `client_max_body_size` → `413` |
| Static files | GET/HEAD, MIME table (34 types), `Content-Length`, `Last-Modified`, strong `ETag`, `Accept-Ranges: bytes`, `Date`, `Server: cnginx/1.0.0` |
| Conditionals | `If-None-Match` (lists, `W/` weak compare, `*`) and `If-Modified-Since` → `304` |
| Ranges | `bytes=a-b`, `bytes=a-`, `bytes=-n`, clamping, `416` with `Content-Range: bytes */size`; multi-range falls back to `200` |
| gzip | `Accept-Encoding` negotiation with `q=` values, `Content-Encoding: gzip`, `Vary: Accept-Encoding`, per type/size/location policy |
| Directories | `301` to trailing slash, index file lookup, HTML autoindex when enabled, `403` otherwise |
| Virtual hosts | `Host` matching against `server_name` per listen port, `default_server` fallback for unknown hosts |
| Reverse proxy | Method/path/query/body forwarding, hop-by-hop headers stripped, `X-Forwarded-For`, `X-Real-IP`, `X-Forwarded-Proto`, `X-Forwarded-Host`, `X-Forwarded-For` append, `proxy_set_header` overrides, chunked request decode, chunked upstream decode, `Connection: close` to upstream, status and header passthrough, upstream pool round-robin with failover, `502`/`504` on failure/timeout |
| TLS | OpenSSL server contexts, TLS ≥ 1.2 (1.2/1.3 negotiated), certificate/key validation at load, keep-alive and proxy over TLS |
| Logging | combined-style access log with `rt=` request time: per-server or http-level, `stdout`/`stderr`/file/`off` |
| Status | `stub_status`: active connections, accepts/handled/requests, plus cginx counters (bytes, proxy, gzip, 4xx/5xx, TLS handshakes, workers) |
| Robustness | `400` malformed, `414` long URI, `431` oversized headers, `413` oversized body, `404`, `403`, `405` with `Allow`, `500`, `502`, `504`; path traversal (`..`, encoded `%2e%2e`, NUL, invalid escapes) rejected with `400` |

## Architecture

* A shared table of listening sockets (deduplicated per address:port:ssl) is
  built from the config; the default server per listener is attached there.
* N worker threads all accept from the shared sockets. Each owns a fixed table
  of `worker_connections` non-blocking connections and a single `poll(2)` loop
  covering the listeners and its connections.
* Connection state machine: accumulate input → parse one request (re-parsed
  incrementally if incomplete) → dispatch → flush output → stream file chunks
  → keep-alive reset or close. Idle keep-alive connections are timed out from
  the poll loop.
* Static bodies stream from the file descriptor 64 KiB at a time; responses
  with single static file or small bodies never copy the file into memory
  (except when gzip-compressing).
* The proxy hop is synchronous inside the worker (non-blocking connect and
  socket reads with poll-based timeouts): it covers connect timeout and read
  timeout and fails over to the next upstream peer.

## Compatibility matrix vs nginx

| Feature | nginx | cnginx 1.0.0 |
| --- | --- | --- |
| nginx-style config, blocks, comments, `include` globs | ✅ | ✅ |
| `worker_processes`, `worker_connections` | ✅ | ✅ (auto → `min(4, CPUs)`) |
| HTTP/1.1 keep-alive, pipelining | ✅ | ✅ |
| HTTP/1.0 | ✅ | ✅ |
| Chunked request bodies / chunked upstream responses | ✅ | ✅ (decoded, re-framed with `Content-Length`) |
| Static files, MIME map, index, autoindex | ✅ | ✅ (built-in 34-type MIME table, `types {}` block not supported) |
| ETag / If-None-Match / If-Modified-Since | ✅ | ✅ |
| Range requests | multi-range | single range (multi-range falls back to `200`) |
| gzip (dynamic) | ✅ | ✅ (no pre-compressed cache; no `gzip_*_level` per type) |
| Virtual hosts (`server_name`, wildcards, default_server) | ✅ | ✅ |
| `try_files`, `rewrite`, `return`, `error_page`, `alias` | ✅ | ❌ not implemented |
| `proxy_pass` (http), path rewrite, `proxy_set_header` | ✅ | ✅ |
| Reverse-proxy variables (`$host`, `$remote_addr`, …) in config values | ✅ | ❌ values are literal strings |
| `upstream` round-robin, weights, failover | ✅ | ✅ (round-robin + weights + 3 attempts; no health checks, no IP hash, no least_conn) |
| Upstream keep-alive pool | ✅ | ❌ one connection per proxied request |
| HTTPS termination (OpenSSL) | ✅ | ✅ TLS 1.2/1.3, PEM cert + key, no SNI-based cert switching |
| HTTP/2, HTTP/3 | ✅ | ❌ not implemented |
| `ssl_protocols`, ciphers, OCSP, client certs | ✅ | ❌ defaults only (TLS ≥ 1.2) |
| Access logs (combined, custom formats) | ✅ | ✅ fixed combined-style format with `rt=` |
| `stub_status` | ✅ | ✅ plus extra counters |
| `location` exact / prefix / regex, `^~` | ✅ | ✅ (regex is POSIX ERE; first match wins; no named captures) |
| Directory traversal protection | ✅ | ✅ rejects `..`, encoded `..`, NUL |
| Graceful reload (`-s reload`), signals beyond stop | ✅ | ❌ stop only (SIGINT/SIGTERM) |
| IPv6 listeners | ✅ | ❌ IPv4 only |
| Unix domain sockets | ✅ | ❌ not implemented |
| Windows | ✅ | ❌ (POSIX only; use WSL2) |
| Rate limiting, caching, FastCGI/uWSGI, gRPC, mail, stream | ✅ | ❌ out of scope |

### Honest gaps

* **HTTP/2** is not implemented (roadmap says "later"). The server speaks
  HTTP/1.1 (and 1.0) only, including over TLS.
* No `rewrite`, `try_files`, `alias`, `error_page`, `return`, or config
  variables; `proxy_set_header` values are literal.
* One upstream connection per proxied request (no pooling), so passthrough
  throughput is bounded by the connect/close cycle per hop.
* A proxy hop blocks the worker thread handling that connection while it waits
  on the upstream (bounded by `proxy_read_timeout`); other connections on the
  same worker wait meanwhile. With `worker_processes 4` four slow upstreams can
  occupy all workers.
* Gzip compresses from disk per request; no in-memory cache of compressed
  bodies, no `Content-Encoding: br`/`deflate`.
* Single byte range only; `If-Range` not supported.
* No SNI-based virtual certificate selection, no client certificate auth, no
  cipher/protocol tuning directives.
* No graceful reload; stopping the process closes active connections.
* IPv4 only; no IPv6 or Unix sockets.
* `include` relative paths resolve against `-p PREFIX` (nginx behaviour).

## Tests

```bash
python3 -m pytest tests/cnginx -q     # 26 tests
scripts/test-all.sh cnginx
```

The suite starts the real binary and covers CLI, config test mode, the 74-check
`--selftest`, static files, MIME, conditionals, ranges, gzip negotiation,
keep-alive + pipelining, directory handling, virtual hosts, logging, stub
status, reverse proxy (rewrite, headers, POST, chunked in/out, pool, failover,
502/504), TLS handshake + keep-alive + proxy over TLS, negative/framing abuse
(400/413/414/431), and 8-client concurrency across 4 workers. See
[tests/cnginx/README.md](../../tests/cnginx/README.md).

## Benchmark

Measured on this Apple M2 MacBook Pro (see
[benchmarks/cnginx/results.md](../../benchmarks/cnginx/results.md)):

| Workload | cnginx | Python `ThreadingHTTPServer` | Ratio |
| --- | ---: | ---: | ---: |
| 1 KiB static, 1 keep-alive conn | 2,293 req/s | 489 req/s | 4.69x |
| 1 KiB static, 8 conns | 4,500 req/s | 1,970 req/s | 2.28x |
| 1 KiB static, 64 conns | 7,514 req/s | 4,244 req/s | 1.77x |
| 100 KiB static, 8 conns | 3,521 req/s (343.8 MB/s) | 2,637 req/s (257.5 MB/s) | 1.34x |
| 64 KiB text, gzip, 8 conns | 1,559 req/s | — | — |
| proxy passthrough, 8 conns | 928 req/s | — | — |
| spawn → first 200 | 68 ms | — | — |
| idle RSS (1 master + 4 workers) | 23.2 MB | — | — |

nginx itself was not installed on the benchmark machine, so the comparison is
against Python's stdlib HTTP server; the numbers were measured with the same
Python client for both servers.

## Repository layout

```
apps/cnginx/
  src/cnginx.cp          single-file Modern C+ implementation
  build.sh, build.ps1    macOS/Linux build; Windows marked unsupported (use WSL2)
  run.sh                 convenience launcher
  examples/              nginx.conf, nginx-tls.conf, html/ sample site
  bin/, dist/            built binary and release artifact (dist/cnginx-macos-arm64)
tests/cnginx/            pytest end-to-end suite (26 tests)
benchmarks/cnginx/       bench.py + results.md
docs/screenshots/cnginx/ terminal.png, proxy-tls.png (+ make_html.py renderer)
```
