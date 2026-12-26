#!/usr/bin/env python3
"""Measured benchmarks for cobs (capture + H.264 encode + MP4 mux + RTMP).

Run from the repository root:

    python3 benchmarks/cobs/bench.py            # prints a table + JSON
    python3 benchmarks/cobs/bench.py --json     # raw JSON only

Everything is measured on this machine; nothing is estimated. ffmpeg is used
as the comparison baseline when it is installed (encoding speed and, if the
avfoundation screen device is reachable, a real screen-capture run).
"""
import json
import os
import shutil
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cobs"
BIN = PROJECT / "bin" / "cobs"
sys.path.insert(0, str(ROOT / "tests" / "cobs"))

from rtmp_server import RtmpTestServer  # noqa: E402


def run(cmd, timeout=300):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)


def ensure_built():
    if not BIN.exists():
        r = run(["bash", str(PROJECT / "build.sh")])
        if r.returncode != 0:
            raise SystemExit(f"build failed:\n{r.stdout}\n{r.stderr}")


def jrun(*args, timeout=300):
    p = run([str(BIN), *[str(a) for a in args]], timeout=timeout)
    payload = None
    try:
        payload = json.loads(p.stdout.strip().splitlines()[-1])
    except (json.JSONDecodeError, IndexError):
        payload = None
    return p, payload


def bench_selftest():
    """VideoToolbox encode of 30 synthetic 640x360 frames + full selftest."""
    encode_ms = []
    total_ms = []
    for _ in range(5):
        t0 = time.perf_counter()
        p, payload = jrun("--selftest", "--json")
        total_ms.append((time.perf_counter() - t0) * 1000.0)
        assert p.returncode == 0 and payload and payload["ok"], p.stdout + p.stderr
        encode_ms.append(payload["encode_ms"])
    return {
        "selftest_total_ms_median": round(statistics.median(total_ms), 1),
        "encode_640x360_30f_ms_median": round(statistics.median(encode_ms), 1),
        "encode_640x360_fps": round(30000.0 / statistics.median(encode_ms), 1),
    }


def bench_record(tmpdir, duration=4.0, max_width=1920):
    out = Path(tmpdir) / "bench-record.mp4"
    if out.exists():
        out.unlink()
    t0 = time.perf_counter()
    p, payload = jrun("record", "-o", out, "--fps", "30", "--max-width", max_width,
                      "--duration", str(duration), "--faststart", "--quiet", "--json")
    wall = time.perf_counter() - t0
    assert p.returncode == 0 and payload and payload["ok"], p.stderr
    size = out.stat().st_size
    realtime = payload["duration_s"] / wall if wall > 0 else 0.0
    inspect_times = []
    for _ in range(5):
        t1 = time.perf_counter()
        q, info = jrun("inspect", out, "--json")
        inspect_times.append((time.perf_counter() - t1) * 1000.0)
        assert q.returncode == 0 and info["validation_ok"]
    return {
        "target_seconds": duration,
        "output_width": payload["width"],
        "output_height": payload["height"],
        "frames": payload["frames"],
        "media_seconds": round(payload["duration_s"], 3),
        "wall_seconds": round(wall, 3),
        "delivered_fps": round(payload["frames"] / payload["duration_s"], 2),
        "dropped_frames": payload["dropped"],
        "file_bytes": size,
        "bitrate_mbps": round(payload["bytes"] * 8 / payload["duration_s"] / 1e6, 2),
        "realtime_factor": round(realtime, 2),
        "inspect_ms_median": round(statistics.median(inspect_times), 1),
    }


def bench_stream(tmpdir, frames=90):
    srv = RtmpTestServer()
    srv.flv_path = str(Path(tmpdir) / "bench-ingest.flv")
    port = srv.start()
    t0 = time.perf_counter()
    try:
        p, payload = jrun("stream", "--url", f"rtmp://127.0.0.1:{port}/live", "--key", "bench",
                          "--fps", "30", "--max-width", "1280", "--frames", str(frames),
                          "--quiet", "--json")
    finally:
        srv.stop()
    wall = time.perf_counter() - t0
    assert p.returncode == 0 and payload and payload["ok"], p.stderr
    return {
        "frames": payload["frames"],
        "wall_seconds": round(wall, 3),
        "delivered_fps": round(payload["frames"] / payload["duration_s"], 2),
        "video_bytes_sent": srv.video_bytes,
        "bitrate_mbps": round(payload["bytes"] * 8 / payload["duration_s"] / 1e6, 2),
        "rtmp_video_messages": srv.video_messages,
    }


def bench_ffmpeg_encode(tmpdir, frames=120, width=1920, height=1200):
    if shutil.which("ffmpeg") is None:
        return None
    src = f"testsrc2=size={width}x{height}:rate=30"
    results = {}
    for name, args in (
        ("ffmpeg_h264_videotoolbox", ["-c:v", "h264_videotoolbox", "-b:v", "4M", "-allow_sw", "1"]),
        ("ffmpeg_libx264_veryfast", ["-c:v", "libx264", "-preset", "veryfast", "-b:v", "4M"]),
    ):
        out = Path(tmpdir) / f"{name}.mp4"
        if out.exists():
            out.unlink()
        cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "lavfi", "-i", src,
               "-frames:v", str(frames), *args, str(out)]
        t0 = time.perf_counter()
        r = run(cmd)
        wall = time.perf_counter() - t0
        if r.returncode != 0 or not out.exists():
            results[name] = {"error": r.stderr.strip()[-200:]}
            continue
        results[name] = {
            "frames": frames,
            "wall_seconds": round(wall, 3),
            "encode_fps": round(frames / wall, 1),
            "file_bytes": out.stat().st_size,
            "bitrate_mbps": round(out.stat().st_size * 8 / (frames / 30.0) / 1e6, 2),
        }
    return results


def bench_ffmpeg_screen(tmpdir, duration=4):
    """Real screen capture via ffmpeg avfoundation, if the device exists."""
    if shutil.which("ffmpeg") is None:
        return None
    probe = run(["ffmpeg", "-hide_banner", "-f", "avfoundation", "-list_devices", "true", "-i", ""])
    if "Capture screen 0" not in probe.stderr:
        return {"available": False, "reason": "avfoundation lists no screen device"}
    out = Path(tmpdir) / "ffmpeg-screen.mp4"
    if out.exists():
        out.unlink()
    cmd = ["ffmpeg", "-hide_banner", "-loglevel", "error", "-y", "-f", "avfoundation",
           "-framerate", "30", "-capture_cursor", "1", "-i", "Capture screen 0:none",
           "-t", str(duration), "-c:v", "h264_videotoolbox", "-b:v", "4M", "-pix_fmt", "yuv420p",
           str(out)]
    t0 = time.perf_counter()
    r = run(cmd)
    wall = time.perf_counter() - t0
    if r.returncode != 0 or not out.exists():
        return {"available": False, "reason": (r.stderr or "ffmpeg failed").strip()[-160:]}
    probe2 = run(["ffprobe", "-v", "error", "-select_streams", "v:0", "-count_frames",
                  "-show_entries", "stream=nb_read_frames,width,height", "-of", "json", str(out)])
    info = json.loads(probe2.stdout)["streams"][0] if probe2.returncode == 0 else {}
    frames = int(info.get("nb_read_frames", 0) or 0)
    return {
        "available": True,
        "target_seconds": duration,
        "frames": frames,
        "wall_seconds": round(wall, 3),
        "delivered_fps": round(frames / duration, 2) if frames else 0,
        "file_bytes": out.stat().st_size,
        "width": info.get("width"),
        "height": info.get("height"),
    }


def main():
    as_json = "--json" in sys.argv[1:]
    ensure_built()
    result = {
        "machine": "Apple MacBook Pro (Apple Silicon arm64)",
        "timestamp": time.strftime("%Y-%m-%d %H:%M:%S"),
        "binary_bytes": BIN.stat().st_size,
        "release_binary_bytes": (PROJECT / "dist" / "cobs-macos-arm64").stat().st_size
        if (PROJECT / "dist" / "cobs-macos-arm64").exists() else None,
    }
    with tempfile.TemporaryDirectory(prefix="cobs-bench-") as tmpdir:
        result["selftest"] = bench_selftest()
        result["record_1920_1200_4s"] = bench_record(tmpdir, 4.0, 1920)
        result["record_1280_800_4s"] = bench_record(tmpdir, 4.0, 1280)
        result["stream_rtmp_1280"] = bench_stream(tmpdir, 90)
        result["ffmpeg_encode_120f"] = bench_ffmpeg_encode(tmpdir)
        result["ffmpeg_screen_capture"] = bench_ffmpeg_screen(tmpdir, 4)
    if as_json:
        print(json.dumps(result, indent=2))
    else:
        print(json.dumps(result, indent=2))
    return 0


if __name__ == "__main__":
    sys.exit(main())
