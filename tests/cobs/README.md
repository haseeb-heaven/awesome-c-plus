# cobs tests

End-to-end tests for `apps/cobs`. They build the app if `bin/cobs` is missing,
then run the real binary: real screen capture, real VideoToolbox encode, real
MP4 files, a loopback RTMP server and the SDL3 GUI through its scripted-input
hook. No network beyond `127.0.0.1` is used.

```sh
# from the repository root
python3 -m pytest tests/cobs -q
```

Requirements: macOS 14+ with Screen Recording permission for the terminal
running the tests (the capture tests fail with exit code 3 without it),
`ffprobe`/`ffmpeg` on PATH for the decode checks (they are optional — the
ffprobe assertions are skipped when it is missing), and SDL3 for the GUI tests.

| File | What it covers |
| --- | --- |
| `cobs_util.py` | helpers: build, run, JSON run, ffprobe, pure-Python MP4 box parser |
| `rtmp_server.py` | minimal RTMP 1.0 ingest server (handshake, chunk stream, AMF0 commands, FLV writer) — also runnable standalone: `python3 tests/cobs/rtmp_server.py 1935 out.flv` |
| `test_cli.py` | `--version`, `--help`, selftest (text + JSON), display/window listing, 22 rejected argument cases, bad display/window/region, inspector on missing/garbage/truncated files |
| `test_muxer.py` | independent byte-level MP4 checks: ftyp brands, mdat size, mvhd/tkhd/mdhd, hdlr, stsd/avc1/avcC SPS/PPS, stts sum, stss, stsz sizes, stco offsets tiling mdat, faststart offsets; corruption detection |
| `test_record.py` | real recordings: frame count and dimensions vs `ffprobe` and `inspect`, decode every frame with `ffmpeg`, faststart layout, region crop (800x600 from a 400x300-point region), max-width downscale, explicit bitrate, quality presets, duration limit, overwrite protection, unwritable path, custom keyint, SIGINT finalisation, permission-denied negative path, window capture (skipped when no on-screen window is available) |
| `test_stream.py` | loopback RTMP: full publish round-trip (handshake, connect/createStream/publish, AVC sequence header, keyframe first, monotonic timestamps), decoded FLV matches the JSON summary, default key `live`, connection refused, publish rejected, connect rejected, permission denied |
| `test_gui.py` | SDL3 window appears and renders (window capture > 15 KB), unknown option rejected, scripted end-to-end recording via the **Start/Stop recording** button, scripted recording via the **R** keyboard shortcut |

Notes:

* The window-capture test and any GUI test need a logged-in macOS desktop
  session; on a headless runner they skip.
* `COBS_FORCE_NO_PERMISSION=1` makes `cobs record`/`cobs stream` take the
  "Screen Recording permission is not granted" path (exit 3) so the negative
  path can be tested without touching System Settings.
* Set `COBS_SKIP_CAPTURE=1` to skip the capture tests if the machine has no
  screen-recording permission.
