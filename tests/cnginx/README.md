# cnginx tests

26 Python tests cover the CLI, unit-level self test, static serving, HTTP/1.1
framing, reverse proxying, TLS, virtual hosts, logging, limits and concurrency.

```bash
# from the repository root
python3 -m pytest tests/cnginx -q
# or through the shared runner (builds the binary if needed)
scripts/test-all.sh cnginx
```

The suite builds `apps/cnginx/bin/cnginx` with `build.sh` if it is missing,
starts the real binary on free loopback ports with temporary document roots and
configs, and speaks HTTP over sockets and `http.client`. It uses no external
network; upstream origins are in-process Python servers on loopback.

## Coverage

| Area | Tests |
| --- | --- |
| CLI | `--help`, `--version`, bad option exit code, `--selftest` (74 internal checks), `-t` config test (good / bad / unknown directive / missing file), `-p` prefix + `include`, `--listen/--root` quick mode + `-g`, `--workers` |
| Static files | MIME types, headers (`ETag`, `Last-Modified`, `Accept-Ranges`, `add_header`), `HEAD`, directory redirect → index → autoindex → 403, percent-decoding, large-file streaming (3 MiB, SHA-256 check), 404/405 |
| Conditionals & ranges | `If-None-Match` (list, weak, wildcard), `If-Modified-Since`, `Range` (closed, open, suffix, clamped, 416, multi-range fallback), `206` |
| gzip | negotiation, `Vary`, decompression round-trip, `gzip_min_length`, non-compressible type, `q=0`, location-level `gzip off` |
| HTTP/1.1 framing | keep-alive, pipelining (3 responses on one socket), `Connection: close`, HTTP/1.0 default close and `Connection: keep-alive` |
| Reverse proxy | path rewrite and pass-through, forwarded request headers, `proxy_set_header`, POST body, chunked request body decoding, chunked upstream response, upstream status passthrough, upstream pool round-robin, failover to a live peer, 502 and 504 (read timeout) |
| TLS | self-signed certificate handshake (TLS 1.2/1.3), keep-alive over TLS, `X-Forwarded-Proto: https`, large POST over TLS, https → plain port failure, missing certificate rejection |
| Virtual hosts & logging | exact / wildcard / default server selection, Host port and case normalization, per-server and http-level `access_log` inheritance, `access_log off` |
| Negative | malformed request line, bad header names, 70 headers → 431, oversized header block → 431, long URI → 414, conflicting `Content-Length`/`Transfer-Encoding` → 400, bad chunk size → 400, body limits (server and location) → 413, binary garbage → 400, empty connect, server healthy afterwards |
| Concurrency | 8 client threads × 40 requests across 4 workers (320 responses) |

## Notes

* `openssl` (Homebrew or system) is needed to generate the test certificate.
* Tests pick free ports dynamically; if a previous run left a `cnginx` process
  behind (`pkill -f apps/cnginx/bin/cnginx`), ports are still chosen fresh.
