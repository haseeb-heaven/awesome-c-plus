# cobs benchmarks

Machine: Apple MacBook Pro (Apple Silicon arm64), macOS 27.2.1, C+ 0.3.3-alpha,
SDL3 3.4.22 (Homebrew), ffmpeg/ffprobe 9.1 (comparison baseline).
Run with `python3 benchmarks/cobs/bench.py` (add `--json` for the raw JSON).

| Metric | cobs | ffmpeg 9.1 (baseline) |
| --- | --- | --- |
| Release binary | 253,864 bytes | — |
| 4 s screen recording, 30 fps target, 1920x1200 | **118 frames**, 29.5 fps delivered, **0 dropped**, 4.00 s media in 4.57 s wall, 0.70 MB | `avfoundation` + `h264_videotoolbox`: 116 frames at native 3360x2100, 29.0 fps delivered, 5.36 s wall, 3.50 MB |
| Live RTMP publish, 90 frames, 1280x800 | **3.77 s** wall, 29.3 fps, 91 video messages (AVC header + 90 frames), 0.27 MB | — |
| Synthetic H.264 encode | 640x360 x 30 frames in **210 ms** (142.8 fps, `--selftest` encode step) | 1920x1200 x 120 frames: **1.15 s** (104.1 fps, `h264_videotoolbox`), **1.19 s** (101.1 fps, `libx264 -preset veryfast`) |
| MP4 `inspect` (validate every table) on the 4 s clip | **15.4 ms** median | — |
| `--selftest` (5 checks incl. one live encode) | **228 ms** median | — |
| Startup + teardown overhead on a 4 s recording | 0.57 s wall over the media length | 1.36 s wall over the target capture length |

Raw output of the recorded run:

```json
{
  "machine": "Apple MacBook Pro (Apple Silicon arm64)",
  "timestamp": "2026-12-26 05:59:49",
  "binary_bytes": 253864,
  "release_binary_bytes": 253864,
  "selftest": {
    "selftest_total_ms_median": 228.3,
    "encode_640x360_30f_ms_median": 210.1,
    "encode_640x360_fps": 142.8
  },
  "record_1920_1200_4s": {
    "target_seconds": 4.0,
    "output_width": 1920,
    "output_height": 1200,
    "frames": 118,
    "media_seconds": 4.0,
    "wall_seconds": 4.569,
    "delivered_fps": 29.5,
    "dropped_frames": 0,
    "file_bytes": 701079,
    "bitrate_mbps": 1.4,
    "realtime_factor": 0.88,
    "inspect_ms_median": 15.4
  },
  "record_1280_800_4s": {
    "target_seconds": 4.0,
    "output_width": 1280,
    "output_height": 800,
    "frames": 118,
    "media_seconds": 3.983,
    "wall_seconds": 4.585,
    "delivered_fps": 29.63,
    "dropped_frames": 0,
    "file_bytes": 375805,
    "bitrate_mbps": 0.75,
    "realtime_factor": 0.87,
    "inspect_ms_median": 15.5
  },
  "stream_rtmp_1280": {
    "frames": 90,
    "wall_seconds": 3.773,
    "delivered_fps": 29.34,
    "video_bytes_sent": 271809,
    "bitrate_mbps": 0.71,
    "rtmp_video_messages": 91
  },
  "ffmpeg_encode_120f": {
    "ffmpeg_h264_videotoolbox": {
      "frames": 120,
      "wall_seconds": 1.153,
      "encode_fps": 104.1,
      "file_bytes": 2048404,
      "bitrate_mbps": 4.1
    },
    "ffmpeg_libx264_veryfast": {
      "frames": 120,
      "wall_seconds": 1.186,
      "encode_fps": 101.1,
      "file_bytes": 2080063,
      "bitrate_mbps": 4.16
    }
  },
  "ffmpeg_screen_capture": {
    "available": true,
    "target_seconds": 4,
    "frames": 116,
    "wall_seconds": 5.359,
    "delivered_fps": 29.0,
    "file_bytes": 3500847,
    "width": 3360,
    "height": 2100
  }
}
```

Notes:

* **Real capture** — `delivered_fps` is encoded frames divided by the MP4 track
  duration. `wall_seconds` includes about half a second of ScreenCaptureKit
  start-up and the moov finalisation. cobs encoded the 3360x2100 Retina display
  downscaled to 1920x1200 (the default `--max-width`), ffmpeg captured the
  native 3360x2100 through AVFoundation. Both hold the 30 fps target.
* **Idle frames** — ScreenCaptureKit reports unchanged screen content as
  *idle* frames. cobs repeats the last pixel buffer for idle ticks so the file
  stays constant-frame-rate (a duplicate frame costs a few hundred bytes).
  Before that fix the same benchmark delivered 12.9 fps with 67 frames marked
  dropped; after it, 29.5 fps with 0 dropped.
* **Encode comparison** — the two ffmpeg encodes are synthetic `testsrc2`
  frames at 1920x1200; the cobs selftest encodes 30 synthetic 640x360 frames
  (a different size). In pure encode throughput ffmpeg (a multi-threaded,
  mature encoder) is faster; cobs's own end-to-end pipeline still sustains the
  30 fps capture target at 1920x1200 with zero dropped frames.
* **File size** differs mostly because the source content is static here and
  the encoders pick different bitrates for static screen content (0.70 MB for
  cobs at `high` quality vs 3.50 MB for ffmpeg at a 4 Mbit/s target).
* **Streaming** goes over loopback to the Python ingest server in
  `tests/cobs/rtmp_server.py`; 91 video messages = 1 AVC sequence header +
  90 access units.
