# cwget tests

End-to-end, integration and negative tests for the Modern C+ download manager
`apps/cwget`. No external network: every test talks to a local fixture server.

```sh
# from the repository root
python3 -m pytest tests/cwget -q

# or through the root runner
scripts/test-all.sh cwget
```

The suite builds `apps/cwget/bin/cwget` with `apps/cwget/build.sh` when the
binary is missing.

## Layout

| File | Purpose |
| --- | --- |
| `range_server.py` | local `ThreadingHTTPServer` fixture (127.0.0.1, OS-chosen port) |
| `test_cwget.py` | 49 end-to-end / integration / negative tests |
| `make_screenshot.py` | re-captures the terminal session in `docs/screenshots/cwget/` |

## Fixture endpoints

| Path | Behaviour |
| --- | --- |
| `/file/<name>?size=N&seed=S` | deterministic bytes, honours `Range` with `206` + `Content-Range` + `Accept-Ranges` |
| `/norange/<name>?size=N` | ignores `Range`, always answers `200` with the full body |
| `/chunked/<name>?size=N` | `Transfer-Encoding: chunked`, no `Content-Length` |
| `/slow/<name>?size=N&rate=B` | range-capable, throttled to `B` bytes/second per connection |
| `/stall/<key>?size=N&cut=N&fail=K` | first `K` responses send `cut` bytes then close the connection |
| `/flaky/<key>?size=N&fails=K&code=503` | first `K` requests return `code`, then the bytes |
| `/hang?ms=N` | sleeps `N` ms before answering (stall-timeout test) |
| `/redirect?to=<encoded path>` | `302` to the given path |
| `/auth/<name>?size=N` | HTTP Basic `alice:secret`, else `401` |
| `/echo` | JSON echo of `User-Agent`, `X-Custom`, `Authorization` |
| `/status/<code>` | bare status response |
| `/__log`, `/__stats`, `/__reset` | request log, counters (incl. `max_concurrent`), reset |

## What is covered

* **Unit layer** — `cwget --selftest`: SHA-256 FIPS vectors, URL filename and
  percent-decoding rules, `Content-Range` parsing, segment planner (layout,
  remainder, caps), resume-state codec (round-trip, tampered layouts, URL/size
  mismatch), backoff schedule, option parser (valid and invalid flags), queue
  line parser.
* **Integration** — sequential and segmented downloads compared byte-for-byte
  with the fixture payload, segment layout verification from the server log,
  parallel connections observed via `max_concurrent`, no-range fallback,
  chunked bodies, redirects, Basic auth, custom headers, rate limiting.
* **Resume** — sequential resume via `Range`, resume against a server that
  ignores Range, already-complete detection (`416`), in-run resume after a cut,
  segmented kill-and-resume from `<file>.cwget`, corrupt state recovery.
* **Faults** — retry until success (503 → 503 → 200), retry exhaustion, no retry
  on 404, error bodies never written to the output file, mirror failover
  (sequential + segmented), all mirrors failing, unreachable host, stall timeout.
* **CLI / output** — progress records, quiet mode, JSON results (ok + error),
  checksum pass/mismatch, queue files (file, stdin, missing file, bad line),
  no-clobber, multiple URLs and exit-code roll-up, 15 negative usage cases.
