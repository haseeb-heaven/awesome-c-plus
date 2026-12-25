# stillroom-backend tests

```sh
python3 -m pytest tests/stillroom-backend -q
```

`test_stillroom.py` starts `compilers-infra/stillroom-backend/bin/stillroom` on a
free localhost port (building it through `build.sh` if needed) and talks HTTP to
it with both `http.client` and raw sockets. 24 tests cover:

* routing: `/`, `/health`, items CRUD, unknown routes (404), wrong methods (405)
* JSON error shape and `Content-Type` / `Content-Length` headers
* item validation, default `value`, bounded names, 404 after delete
* `/api/bench` (default and explicit `n`) and `/api/stats`
* request arena: `resets == requests`, `high_water` bounded and flat across
  50 requests, `overflows == 0`, `--arena=` capacity
* HTTP behaviour: keep-alive on one connection, `Connection: close`, HTTP/1.0,
  pipelined requests, a POST body split across packets, 24 concurrent
  connections, 300 requests on one connection, malformed request line (400),
  oversized body (413)
* process lifecycle: usage errors, port already in use, clean SIGTERM shutdown

No network access beyond localhost is required.
