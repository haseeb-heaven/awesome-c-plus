# chaproxy tests

End-to-end tests for the HTTP + TCP load balancer. Everything binds to
`127.0.0.1` on ephemeral ports and needs no network access.

```sh
python3 -m unittest discover -s tests/chaproxy -p 'test_*.py' -v
# or
scripts/test-all.sh chaproxy
```

The suite builds `apps/chaproxy/bin/chaproxy` with `apps/chaproxy/build.sh` if
it is missing, starts throwaway Python upstreams (HTTP, raw TCP, dead ports)
and a fresh `chaproxy` process per test class, then drives the proxy over real
sockets.

| File | Tests | What it covers |
| --- | ---: | --- |
| `test_chaproxy_cli.py` | 39 | `--help`, `--version`, `--selftest` (118 in-process checks), `--check` valid/invalid configs (22 negative cases with line numbers), missing/unknown options, bind failures for both listeners, SIGTERM/SIGINT graceful shutdown |
| `test_chaproxy_http.py` | 52 | round-robin and weights, least-connections with an in-flight slow request, longest-prefix routing, POST body + forwarding headers, chunked request bodies, `Expect: 100-continue`, HEAD, keep-alive, HTTP/1.0, absolute-form targets, pipelining, 1 MiB response, 512 KiB upload, status pass-through, upstream keep-alive reuse/disable, stats text/JSON/Prometheus, in-band stats path, token auth, 16 malformed-request/negative cases |
| `test_chaproxy_failover.py` | 13 | retry on refused and dropped connections, retry budget exhaustion (`502`), POST not retried after send by default, `retry_all_methods`, response-timeout retry, `504` without budget, connect timeout, truncated response accounting, idle client timeout |
| `test_chaproxy_health.py` | 7 | ejection after `unhealthy_threshold` failures, recovery after `healthy_threshold` successes, probe path + expected status + any-2xx, active checks disabled, `fail_open` true/false, TCP-mode probes |
| `test_chaproxy_tcp.py` | 10 | TCP round-robin, 256 KiB payload integrity, 20-message streaming, half-close propagation, idle timeout, least-connections, failover to a live server, all-down close, drop-upstream behaviour, TCP stats |

`helpers.py` holds the upstream servers, config builder and process wrapper
shared by all suites. It waits for the proxy's `listening on` log line instead
of opening a probe connection, so TCP statistics only count real clients.
