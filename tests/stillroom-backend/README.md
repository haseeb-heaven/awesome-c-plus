# stillroom-backend tests

```sh
python3 -m pytest tests/stillroom-backend -q
```

`test_stillroom.py` starts `apps/stillroom-backend/bin/stillroom` on a free
localhost port with an isolated `--data` directory (building it through
`build.sh` if needed) and talks HTTP to it with both `http.client` and raw
sockets. 38 tests cover:

* routing and JSON errors: `/`, `/health`, unknown routes (404), wrong methods
  (405), Canvas protocol requiring `GET`, `Server`/`Content-Type` headers
* the initial Stillroom state: default `Europe/Lisbon` daily `04:00` schedule,
  six starter themes, empty rules/frames/photos
* uploads: PNG and JPEG magic/dimension checks, SHA-256 ids, duplicate
  detection, filename date parsing, invalid uploads (422), a large streamed
  upload (no in-memory buffering), and byte-identical photo delivery
* photo API: `/api/photos` page, `/api/photos/<id>`, `/api/photo-ids`,
  `/api/thumb/<id>`, exclude, date override, delete and selection-change error
* settings validation (timezone, cadence, times) and timezone-aware next wake
* frames: `frame_add` token + first wake ≈ 1 minute, `frame_update`, preview
  without contacting the frame, unknown actions, discover, unreachable device
  actions (422)
* the frame pull workflow end to end: first pull offer with image URL and
  next wake, byte-for-byte image download, recorded history, idempotent
  retry by `pull_id` and by `cron_time`, signal success/failure validation,
  new offer at the next wake, keep-current-picture when no photo matches a
  names rule, keep-current-picture when an offered photo is excluded/deleted
* protocol validation: missing/wrong token (401), missing fields (400), device
  binding, unknown receipts, bad `success` value, unknown image (404)
* persistence of photos, frames, offers and confirmations across a restart
* request arena accounting (`high_water` flat, zero overflows), keep-alive,
  `Connection: close`, HTTP/1.0, pipelining, 24 concurrent connections,
  300 requests on one connection, malformed request line (400), oversized
  body (413)
* process lifecycle: usage errors, port already in use, clean SIGTERM, `--arena`

No network access beyond localhost is required.
