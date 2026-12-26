# cobs — screen recorder and RTMP broadcaster in C+

`cobs` records the macOS screen to H.264 MP4 and can publish the same live
picture over RTMP. It has a real CLI (`record`, `stream`, `list`, `inspect`,
`gui`, `--selftest`) and an SDL3 control panel with a live preview. The whole
pipeline is Modern C+ — screen capture and hardware encoding are reached
through a thin Objective-C C-ABI bridge (`src/bridge.m`), everything else
(muxer, inspector, RTMP client, FLV writer, session logic, CLI, GUI) is C+.

![cobs control panel while recording](../../docs/screenshots/cobs/gui-recording.png)

| CLI recording + `inspect` + `ffprobe` | RTMP publish to a local ingest |
| --- | --- |
| ![cobs record session](../../docs/screenshots/cobs/cli-record.png) | ![cobs stream session](../../docs/screenshots/cobs/cli-stream.png) |

## Why C+?

* **The container and protocol code is the bulk of the app, and it is C+.**
  `src/mp4.cp` writes an ISO BMFF file by hand (ftyp, mdat, mvhd, tkhd, mdhd,
  hdlr, vmhd, dinf, stbl with stsd/avc1/avcC, stts run-length timing, stss,
  stsc, stsz, stco or co64, optional `--faststart` moov-before-mdat) and parses
  the result back to validate it. `src/rtmp.cp` implements the RTMP 1.0 chunk
  stream, the simple handshake, an AMF0 encoder/decoder, `connect` /
  `createStream` / `publish` / `onStatus`, and FLV/AVC video tags.
* **Memory safety where it matters.** The C+ modules compile in the default
  checked mode (`--default --no-werror`), with nullable pointers annotated
  (`CPLUS_NULLABLE`) and the ownership/bounds analysers active. All buffer
  growth uses checked realloc pairs; the runtime bounds checks caught a real
  bug during development (a stack 4-byte chunk-size payload used as a generic
  send buffer extent — fixed by sending the protocol-control message directly).
* **Only the Apple frameworks need Objective-C.** `src/bridge.m` is a pure C
  ABI (`src/bridge.h`): ScreenCaptureKit (`SCStream`, `SCContentFilter`),
  VideoToolbox (`VTCompressionSession`), window/display enumeration and a
  `vImage` preview scaler. It never contains policy, timing, muxing or
  networking.

## Features

* **Capture sources** — a whole display (any connected display), a region of
  the display in points (`--region x,y,w,h`), or one window by CGWindowID or
  by title/app text (`--window`). Retina native pixels; `--max-width`
  downscales (default 1920).
* **H.264 encoding** — VideoToolbox real-time session, Main or High profile
  (`--profile`), no B-frames (monotonic DTS = PTS), average bitrate + 1-second
  data-rate limit, keyframe interval (`--keyint`, default 2 s). Frame rate
  1–120 fps (`--fps`).
* **Quality presets and explicit bitrate** — `low` / `medium` / `high` /
  `ultra` map to bits-per-pixel targets (0.015 / 0.035 / 0.060 / 0.100), or
  pass `--bitrate 4000k` / `6M`.
* **Constant frame rate on a static screen** — ScreenCaptureKit reports
  unchanged content as idle frames; cobs repeats the last pixel buffer so the
  video keeps the requested cadence instead of stuttering.
* **MP4 output** — own muxer with `avcC`, `stss` sync samples, run-length
  `stts` from real presentation timestamps, `stco` (or `co64` past 4 GB), and
  `--faststart` (moov before mdat) for progressive playback.
* **RTMP 1.0 publishing** — simple handshake, chunk stream with 64 KiB chunk
  size, AMF0 `connect` / `releaseStream` / `FCPublish` / `createStream` /
  `publish` / `deleteStream`, AVC sequence header + FLV video tags, keyframe
  and timestamp handling, server `onStatus` / `_error` surfacing.
* **`cobs inspect`** — parses any MP4 cobs writes (or another ISO BMFF file)
  and validates the sample tables: sample count, stts coverage, stco entries,
  offsets inside mdat, and the first NAL length prefix. Human or `--json`.
* **`cobs list`** — displays (pixels, points, scale, main) and capturable
  on-screen windows, as a table or `--json`.
* **SDL3 GUI** — live preview, display/window/region selectors, fps / quality
  / width chips, cursor toggle, output path, fast start, exclude-self, record
  and Go live buttons, live stats, recent recordings, status bar, keyboard
  shortcuts (`R` record, `S` go live, `Q` quit).
* **Self-contained checks** — `--selftest` muxes synthetic samples, validates
  faststart layout, rejects bad input, runs the RTMP AMF0/URL checks and
  encodes 30 real 640x360 frames through VideoToolbox.
* **Automation hook** — `cobs gui --script <file>` replays `click x y` /
  `key r` / `text ...` / `wait s` / `quit` commands through the real SDL event
  loop, which is how the GUI end-to-end tests drive the panel without touching
  a physical pointer.

## Compatibility matrix

| Area | Status | Notes |
| --- | --- | --- |
| macOS screen capture (ScreenCaptureKit) | ✅ | macOS 14+; single display, region or window |
| H.264 encode (VideoToolbox) | ✅ | Main / High profile, real-time, hardware encoder |
| MP4 muxer | ✅ | `stco` up to ~4 GB, then `co64`; `--faststart`; verified by `ffprobe` and `ffmpeg` decode |
| MP4 inspector / validator | ✅ | human + `--json`; detects truncated files and bad sample tables |
| RTMP publishing | ✅ | RTMP 1.0 plain TCP; simple handshake |
| RTMPE / RTMPS (TLS) | ❌ | not implemented |
| RTSP / RTP output | ❌ | RTMP was chosen for the streaming path |
| Audio capture (microphone / system) | ❌ | video-only MP4 and FLV; the scope marks audio optional |
| H.265 / AV1 / VP9 | ❌ | H.264 only |
| Region and window selection | ✅ | region in display points; window by id or title text |
| fps, quality, explicit bitrate, keyint, max width, cursor | ✅ | see `--help` |
| Live preview | ✅ | SDL3 panel, `vImage` downscaled BGRA |
| Linux | ❌ | build.sh exits with a clear message: ScreenCaptureKit and VideoToolbox are macOS-only |
| Windows | ❌ | build.ps1 exits non-zero with the same explanation |
| Multiple recorders in one process | ❌ | one capture session at a time |
| Software H.264 fallback | ⚠️ | not selected explicitly; VideoToolbox may pick a software encoder itself |

## Build

Requirements: macOS 14 or newer, the C+ compiler 0.3.3-alpha (found through
`$CPLUS`, `~/.capy/work/cplus-sdk/bin/c+`, or `c+` on `PATH`), and SDL3 for
the GUI (`brew install sdl3`, headers in `/opt/homebrew/include`, library in
`/opt/homebrew/lib`). `clang` (Xcode command-line tools) compiles the bridge.

```sh
cd apps/cobs
./build.sh              # release build -> bin/cobs + dist/cobs-macos-arm64
./build.sh --debug      # debug build
./bin/cobs --selftest   # 5/5 checks, includes one live VideoToolbox encode
```

`build.sh` also works through the repository-level `scripts/build-all.sh cobs`.

**Linux / Windows** — not supported. The capture and encoding back-ends are
Apple frameworks; `build.ps1` documents the reason and exits non-zero.

## Usage

```sh
# record 10 seconds of the main display at 30 fps to a faststart MP4
cobs record -o demo.mp4 --duration 10 --fps 30 --faststart

# record a 640x400-point crop of display 1 for 5 s at 60 fps, ultra quality
cobs record -o crop.mp4 --display 1 --region 0,0,640,400 --fps 60 --quality ultra --duration 5

# capture one window (id from `cobs list windows`, or a title/app substring)
cobs list windows
cobs record -o window.mp4 --window Safari --frames 120

# explicit bitrate, high profile, no cursor, native resolution
cobs record -o full.mp4 --bitrate 12M --max-width 0 --no-cursor

# publish live to an RTMP server (any URL ending in an app name)
cobs stream --url rtmp://localhost:1935/live --key demo --fps 30 --max-width 1280

# inspect / verify an MP4, or get machine-readable output
cobs inspect demo.mp4
cobs inspect demo.mp4 --json
cobs record -o out.mp4 --frames 60 --json      # JSON result summary on stdout

# the SDL3 control panel
cobs gui
```

Every command supports `--help` (`cobs --help`, `cobs gui --help`).

### Exit codes

| Code | Meaning |
| --- | --- |
| 0 | success |
| 1 | usage error (bad option, bad URL, bad region, unknown source) |
| 2 | file error (output exists without `--overwrite`, cannot create, broken MP4) |
| 3 | capture or Screen Recording permission error |
| 4 | encoder failure |
| 5 | network / RTMP error (connect, publish rejected, connection lost) |
| 6 | `--selftest` failure |

## How it fits together

```mermaid
flowchart LR
  SCK[ScreenCaptureKit SCStream] --> BR[C ABI bridge.m]
  BR --> VT[VideoToolbox H.264]
  VT --> REC[recorder.cp sink]
  REC --> MP4[mp4.cp muxer + inspector]
  REC --> RTMP[rtmp.cp RTMP/FLV client]
  CLI[main.cp CLI] --> REC
  GUI[gui.cp SDL3 panel] --> REC
  GUI --> BR
```

| File | Role |
| --- | --- |
| `src/bridge.h`, `src/bridge.m` | C ABI + Objective-C: ScreenCaptureKit capture, VideoToolbox encode, lists, preview scaler, selftest encoder |
| `src/mp4.hp`, `src/mp4.cp` | MP4 muxer (faststart, co64) and independent parser/validator |
| `src/rtmp.hp`, `src/rtmp.cp` | RTMP 1.0 client, AMF0, FLV/AVC tagging, URL parser, offline selftest |
| `src/recorder.hp`, `src/recorder.cp` | session glue: the bridge sink writes the MP4 or publishes the FLV tags |
| `src/main.cp` | CLI: record, stream, list, inspect, selftest, argument validation |
| `src/gui.cp` | SDL3 control panel and scripted-input test driver |

## Tests

```sh
python3 -m pytest tests/cobs -q
```

72 tests (71 pass on this machine; the window-capture test skips when no
eligible on-screen window is available): CLI surface and argument validation
(negative tests for every option), the real selftest, display/window
enumeration, real screen recordings
verified with `ffprobe`, a pure-Python MP4 box parser, faststart layout
checks, region and max-width geometry, overwrite protection, unwritable
output, SIGINT finalisation, an RTMP ingest server test that validates the
handshake, commands, AVC sequence header and decodes the received FLV, RTMP
negative cases (refused connection, rejected connect, rejected publish,
permission denied), and the scripted SDL GUI end-to-end runs. Details in
[tests/cobs/README.md](../../tests/cobs/README.md).

## Benchmarks

Measured on the Apple Silicon MacBook Pro (arm64), macOS 27.2.1, C+ 0.3.3-alpha.

| Metric | cobs | ffmpeg 9.1 |
| --- | --- | --- |
| 4 s recording @1920x1200, 30 fps target | 118 frames, **29.5 fps** delivered, **0 dropped**, 4.57 s wall | 116 frames @3360x2100, 29.0 fps, 5.36 s wall |
| Live RTMP, 90 frames @1280x800 | 3.77 s wall, 29.3 fps | — |
| Release binary | 253,864 B | — |
| `inspect` of the 4 s MP4 | 15.4 ms | — |
| `--selftest` | 228 ms | — |

Full numbers, the raw JSON and the interpretation caveats:
[benchmarks/cobs/results.md](../../benchmarks/cobs/results.md).

## Known gaps

* No audio (neither microphone nor system audio) — MP4 and FLV carry video
  only.
* No RTMPS/TLS, no RTMPE, no digest authentication; plain RTMP only.
* No RTSP/RTP, no file playback, no editing or trimming.
* macOS-only by construction (ScreenCaptureKit + VideoToolbox).
* The GUI has no clip library or settings persistence; it is a recorder
  control panel.
