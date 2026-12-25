# stillroom — Stillroom's photo scheduler backend in C+

A C+ reimplementation of [Stillroom](https://github.com/goncalossilva/stillroom)'s
backend: the self-hosted photo scheduler for BLOOMIN8 Canvas e-ink frames.
It speaks the same **Schedule Pull** protocol (`/eink_pull`, `/eink_signal`,
`/eink_images/<file>`) and the same dashboard API (`/api/state`, `/api/photos`,
`/api/action`, `/api/thumb/<id>`, …) with the same JSON shapes and workflow, so
the Canvas frames and the original dashboard's request/response contracts line
up. Uploaded photos are stored in a data directory, a daily schedule with
timezone computes the next wake, offers are recorded and confirmed, and
selection varies photos across years and recent offers.

`stillroom <port> --data=DIR` starts a single-threaded, allocation-free HTTP/1.1
server with a small route table. Every request is served out of one preallocated
**request arena** that is reset (not freed) after the response, so steady-state
request handling does no heap allocation and the resident set stays flat.
Uploaded bytes and image bodies are streamed to/from disk.

```
$ stillroom 13536 --data=/tmp/stillroom-data
stillroom listening on http://127.0.0.1:13536  arena=262144 bytes
$ curl -s localhost:13536/api/state | jq .settings
{ "timezone": "Europe/Lisbon", "cadence": 1, "cadence_unit": "days", "times": ["04:00"] }
```

## Routes

| Method | Path | Response |
| --- | --- | --- |
| `GET` | `/` | service + route index |
| `GET` | `/health` | `{"status":"ok","uptime_ms":N}` |
| `GET` | `/api/state` | dashboard state: photos page, `photo_days`, settings, rules, themes, frames with `preview` + `history`, `today`, `calculated` dates |
| `GET` | `/api/photos` | photo page (`photos`, `photo_total`, `analysis_pending`, `library_revision`, `photo_days`) |
| `POST` | `/api/photos` | raw JPEG/PNG body + `X-Photo-Name` → `{"status":"added"|"duplicate","id":"<sha256>"}` |
| `GET` | `/api/photos/<id>` | one photo, or `404 {"error":"Photo not found"}` |
| `GET` | `/api/photo-ids` | `["<sha256>", …]` sorted by photo date |
| `GET` | `/api/thumb/<id>` | uploaded photo bytes (see gaps) |
| `GET` | `/api/themes/<id>` | starter theme detail (`confirmed`/`suggested`/`possible`/`rejected` empty) |
| `GET` | `/api/subjects`, `/api/subject-matches`, `/api/unnamed-subjects` | `[]` (subject ML out of scope) |
| `GET` | `/api/frames/<id>/snapshot` | `404` (no device gallery capture) |
| `GET` | `/api/updates` | one `text/event-stream` update event, then close |
| `POST` | `/api/action` | `frame_add`, `frame_update`, `settings`, `rule_save`, `rule_order`, `rule_delete`, `photo_date`, `exclude`, `photo_delete`, `theme_save`, `discover` |
| `GET` | `/eink_pull` | Canvas Schedule Pull: `x-access-token`, `device_id`, `pull_id`, optional `cron_time`, `battery` |
| `GET` | `/eink_signal` | `x-access-token`, `pull_id`, `success=0|1` → `{"status":200,"message":"Feedback recorded"}` |
| `GET` | `/eink_images/<filename>` | offered JPEG/PNG bytes, only while the offer is valid |
| `GET` | `/api/bench?n=100000` | integer benchmark: `n`, `elapsed_us`, `ops_per_sec`, `checksum` |
| `GET` | `/api/stats` | request counters + **request-arena** usage |

Errors are JSON: `{"error":"…"}` (400 malformed device request, 401 unknown
frame/receipt `"Frame request not accepted"`, 404 unknown path/photo/image,
405 wrong method, 413 body too large, 422 validation, 503 storage unavailable).

### Schedule Pull workflow

1. `POST /api/action {"op":"frame_add","host":"192.168.1.50","name":"Hall","orientation":"portrait"}`
   registers the frame, returns its `token`, and sets the first wake to about
   one minute from now.
2. `GET /eink_pull?device_id=…&pull_id=…&battery=80` with `x-access-token: <token>`.
   The first pull records an offer (photo, orientation, generated filename,
   reason, next wake) and answers:
   `{"status":200,"type":"SHOW","message":"Household selection","data":{"next_cron_time":"…","image_url":"<origin>/eink_images/<32hex>_P.jpg"}}`.
   If nothing qualifies: `{"status":204,"message":"Keep the current picture","data":{"next_cron_time":"…"}}`.
3. A retry with the same `pull_id`, or a new `pull_id` with the same
   `cron_time`, returns the **same** offer without creating another one.
4. `GET /eink_signal?pull_id=…&success=1` confirms the display (`0` records a
   failure). Confirmed offers feed **Current** (the latest confirmed entry in
   `history`); pending/failed entries stay visible in history.
5. **Preview** is `frames[].preview` in `/api/state`: it computes the next pick
   without contacting the frame and without creating an offer.

### Modelled original shapes

* `frame_add` returns `{"ok":true,"id":…}` plus `token` and `next_wake`
  (the upstream arms the token on the panel over the local device API; see gaps).
* `settings`: `{"op":"settings","timezone":"Europe/Lisbon","cadence":1,"cadence_unit":"days","times":["04:00"]}`.
  `times` is sorted/deduplicated; hourly schedules take one start time.
* `rule_save`: `{"op":"rule_save","title":"Birthday","kind":"annual|once|easter|carnival|first_sunday_of_may","start":"12-25","end":null,"frame_ids":[…],"names":[…],"themes":[…],"cadence":null,"cadence_unit":"days","times":null}`.
* `frame_update`: `{"op":"frame_update","id":…,"name":…,"orientation":"portrait|landscape","smart_enhance":true}`.
* `photo_delete`: `{"op":"photo_delete","ids":[…]}`, `exclude`:
  `{"op":"exclude","photo_id":…,"excluded":true}`, `photo_date`:
  `{"op":"photo_date","photo_id":…,"date":"YYYY-MM-DD"|null}`.

## Fidelity mapping

| Original Stillroom feature | Our C+ implementation |
| --- | --- |
| Schedule Pull (`GET /eink_pull`, `x-access-token`, `device_id`, `pull_id`, `cron_time`, `battery`) | Same route, header and query; validates device binding, records receipts for `pull_id` and `cron_time`, returns the same `SHOW` / 204 JSON shapes |
| Idempotent retries (same `pull_id` or `cron_time` → same offer) | `receipts` + `deliveries` keyed by `(frame, slot)`; retries reuse the recorded filename and `next_cron_time` |
| `/eink_signal` success/failure | Same route; `confirmed` set once to true, failures recorded; unknown receipt → 401 |
| `/eink_images/<32hex>_P.jpg` with 24 h expiry | Same 38-char filename validation, expiry check, availability/exclusion check; bytes streamed from disk |
| Frame registration: token, first wake ≈ 1 min | `frame_add` generates a 32-hex token and sets `next_wake = now + 60 s`; since there is no local panel provisioning, the token is returned in the action response and frame JSON |
| Default daily schedule, timezone + refresh time | Config defaults to `Europe/Lisbon`, 1 day, `04:00`; next-wake uses the system IANA tz database, DST gaps, daily/hourly cadences |
| Special dates (once/annual/Easter/Carnival/first Sunday of May), cadence/time overrides, ordering | `rule_save`, `rule_order`, `rule_delete`; rules take precedence in list order; date matching and calculated dates implemented; `calculated` included in `/api/state` |
| Calendar eligibility (names/themes filters) | Rules with names or themes qualify no photo in this subset (no subject/theme ML), so the frame gets "Keep the current picture" with the original-style reason; rules without filters allow any available non-excluded photo |
| Deterministic selection with variety | `choose_photo`: last 12 offers per frame (recency weights), other frames' latest offer and plans (0.9/1.0), year-distance variety, exact-repeat penalty, household rotation window of N offers, ascending id tie-break |
| Preview next pick without contacting the frame | `/api/state` ensures plans in wake order and returns `preview` (`photo_id`, `reason`, `crop`, `rule_id`); no delivery is created |
| Current = most recent confirmed photo | Frame `history` returns the last 8 photo offers plus the latest confirmed offer even if older, with `confirmed` true/false/null like upstream |
| Photo upload + dedup by SHA-256, JPEG/PNG validation, dimensions, filename date | Raw streaming upload; magic + dimension checks; SHA-256 id; `added`/`duplicate`; filename `YYYY-MM-DD`/`YYYYMMDD` capture date; `x-photo-name` decoded |
| `/api/photos`, `/api/photos/<id>`, `/api/photo-ids`, `/api/thumb/<id>`, `/api/frames/<id>/snapshot`, `/api/state`, `/api/updates` | Same routes/shapes for the catalog and state; thumbnails return the uploaded bytes (no resize); snapshot is 404 (no device) |
| `/api/action` catalog operations | `frame_add`, `frame_update`, `settings`, `rule_save`, `rule_order`, `rule_delete`, `photo_date`, `exclude`, `photo_delete`, `theme_save`, `discover` |
| Persistence (SQLite in upstream) | Atomic tab-separated `catalog.tsv` in `--data=DIR` plus `sources/<sha256>.<ext>`; photos, frames, deliveries, receipts, rules, themes and settings survive restart |
| Request arena / flat memory | `RequestArena` (default 256 KB), static connection table, fixed catalog tables; uploads and image responses stream from disk |
| Starter themes, theme detail, subject endpoints | Six starter themes stored; `/api/themes/<id>` shape matches; subjects/matches return `[]` |
| Discover frames on LAN | `{"op":"discover"}` returns `{"candidates":[]}` (no mDNS) |
| Frame sync / Show now / gallery snapshot | Not possible without the Canvas local API; actions return 422 "The frame could not be reached" |

### Still not covered (honest gaps)

* **Subject recognition and theme analysis (ML)** — out of scope. There are no
  face/pet detections, labels, suggested merges, theme scores, or drawn
  regions; `/api/subjects`, `/api/subject-matches` are empty and label/confirm/
  region actions return 422. Rules that filter by names/themes therefore match
  nothing and the frame keeps its picture.
* **JPEG re-encoding, cropping, Smart Enhance, thumbnails** — we serve the
  original uploaded bytes (with its PNG/JPEG content type) for both
  `/eink_images` and `/api/thumb`; `crop` geometry is computed and recorded in
  offers/history, but the served image is not cropped/resized and the filename
  suffix still carries the orientation.
* **HEIC/HEIF** — only JPEG and PNG magic are accepted (upstream also accepts
  up to 256 MiB and 64 MP); 256 MiB is still the streamed upload cap.
* **Device integration** — no mDNS discovery, panel HTTP provisioning, gallery
  upload Show now, device status sync, battery/firmware read, or snapshot
  capture. `frame_add` does not replace a panel's schedule; it saves the frame
  and gives the caller the token to configure the device/simulator.
* **Dashboard UI and static assets** — `/` returns a JSON route index rather
  than the original HTML dashboard; `/api/updates` sends one SSE baseline
  instead of streaming changes.
* **Full upstream selection scoring** — no scene embeddings, near-duplicate
  detection, subject preferences, calendar proximity, or cached cross-frame
  planning beyond the simplified year/rotation model described above.
* **Origin/middleware checks** — the dashboard-origin middleware, size limits
  on action bodies, and subject-edit route are not enforced; LAN-only access is
  assumed as upstream documents.
* **SQLite schema/migration compatibility** — our data dir uses its own
  `catalog.tsv`, not an upstream `stillroom.sqlite3` database.

## Routes not kept from the skeleton

The original `/api/items` CRUD demo routes were replaced by the Stillroom
catalog API; `/health`, `/api/bench` and `/api/stats` remain as utilities.

## Build

```sh
./build.sh          # macOS / Linux: c+ build src/stillroom.cp --release -o bin/stillroom
./build.ps1         # Windows: NOT SUPPORTED — see build.ps1 (POSIX poll/sockets)
```

Only libc and POSIX sockets are used; there is no dependency on any HTTP,
JSON, image or timezone library.

## Run

```
stillroom <port> [--host=127.0.0.1] [--arena=262144] [--data=DIR]
                 [--origin=http://127.0.0.1:<port>] [--verbose]
```

```sh
./bin/stillroom 13536 --data=/tmp/stillroom-data
curl -s localhost:13536/api/state | python3 -m json.tool | head
# upload a photo
curl -s -X POST --data-binary @photo.png \
  -H 'X-Photo-Name: 2021-07-04%20holiday.png' \
  localhost:13536/api/photos
# register a frame, then watch the schedule pull response
curl -s -X POST -H 'Content-Type: application/json' \
  -d '{"op":"frame_add","host":"192.168.1.50","name":"Hall","orientation":"portrait"}' \
  localhost:13536/api/action
curl -s 'localhost:13536/eink_pull?device_id=sim&pull_id=p1&battery=80' \
  -H "x-access-token: <token from frame_add>"
```

## Tests

```sh
python3 -m pytest tests/stillroom-backend -q      # 38 tests
```

The suite starts the real binary on a free port with its own data directory
and speaks HTTP: initial state and default schedule, PNG/JPEG upload and
duplicate detection, large streamed upload, photo routes, exclude/date/delete,
settings validation, timezone-aware next wake, frame registration/token/first
wake, preview, the full pull → retry → signal → history workflow, keep-current
picture for unqualified rules and excluded photos, protocol validation, state
persistence across restart, arena accounting, keep-alive/pipelining/concurrency
and process lifecycle. See `tests/stillroom-backend/README.md`.

## Benchmark

`python3 benchmarks/stillroom-backend/bench.py --write` on an Apple M2
(macOS, Python 3.15). The baseline is a tiny Python `ThreadingHTTPServer`
serving the same `/health` JSON:

See `benchmarks/stillroom-backend/results.md` for the measured table. The C+
process keeps its own state in a 256 KB request arena plus static connection
and catalog tables; uploads and image bodies stream from disk.

## Screenshots

| | |
| --- | --- |
| ![routes](../../docs/screenshots/stillroom-backend/routes.png) | ![benchmark](../../docs/screenshots/stillroom-backend/benchmark.png) |
| route/arena transcript | startup/RSS/throughput vs the Python baseline |

## Notes from development

The earlier skeleton (generic items CRUD) was replaced with the Stillroom
backend. Two real bugs were found while building the protocol: JSON property
scanners and query parameters must be initialized before optional lookups
(an unset `end` date crashed the calendar matcher), and pipelined responses
need the input loop to keep draining buffered requests once a response is
written. Both are covered by tests.
