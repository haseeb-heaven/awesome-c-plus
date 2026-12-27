"""End-to-end recording tests: real ScreenCaptureKit capture + H.264 MP4."""
import json
import os
import signal
import subprocess
import sys
import time
from pathlib import Path

import pytest

from cobs_util import (BIN, PROJECT, LOCKED_REASON, count_frames_ffprobe, ensure_built, ffprobe,
                       have_ffprobe, run_cobs, run_json, screen_locked, top_level_boxes, wait_for)

pytestmark = [pytest.mark.skipif(sys.platform != "darwin", reason="cobs is macOS-only (ScreenCaptureKit/AVFoundation)"),
              pytest.mark.skipif(os.environ.get("COBS_SKIP_CAPTURE") == "1",
                                reason="capture tests disabled by COBS_SKIP_CAPTURE=1"),
              pytest.mark.skipif(screen_locked(), reason=LOCKED_REASON)]


def _record(out, *extra, timeout=180):
    proc, payload = run_json("record", "-o", out, "--json", *extra, timeout=timeout)
    assert proc.returncode == 0, f"record failed: {proc.stderr}\n{proc.stdout}"
    assert payload is not None and payload["ok"] is True
    return payload


def test_record_clip_matches_ffprobe_and_inspect(tmp_path):
    out = tmp_path / "clip.mp4"
    payload = _record(out, "--frames", "45", "--fps", "30", "--quiet")
    assert payload["frames"] >= 45
    assert payload["width"] % 2 == 0 and payload["height"] % 2 == 0
    assert payload["width"] <= 1920
    assert payload["duration_s"] > 1.0
    assert payload["bytes"] > 10_000
    assert payload["keyframes"] >= 1
    assert out.exists() and out.stat().st_size > payload["bytes"]

    proc, info = run_json("inspect", out, "--json")
    assert proc.returncode == 0, proc.stderr
    assert info["validation_ok"] is True
    assert info["samples"] == payload["frames"]
    assert info["keyframes"] == payload["keyframes"]
    assert info["width"] == payload["width"] and info["height"] == payload["height"]
    assert info["codec"] == "h264"
    assert info["profile"] == "High"
    assert info["avcc_len_size"] == 4
    assert info["sps_len"] > 4 and info["pps_len"] > 1
    assert info["faststart"] is False

    if have_ffprobe():
        data = ffprobe(out)
        v = data["streams"][0]
        assert v["codec_name"] == "h264"
        assert v["profile"] == "High"
        assert int(v["width"]) == payload["width"]
        assert int(v["height"]) == payload["height"]
        assert int(v["nb_frames"]) == payload["frames"]
        assert abs(float(data["format"]["duration"]) - payload["duration_s"]) < 0.25
        assert count_frames_ffprobe(out) == payload["frames"]


def test_record_faststart_orders_moov_before_mdat(tmp_path):
    out = tmp_path / "fast.mp4"
    payload = _record(out, "--frames", "30", "--faststart", "--quiet")
    boxes = [t for t, _, _ in top_level_boxes(out)]
    assert boxes[0] == "ftyp"
    assert boxes.index("moov") < boxes.index("mdat")
    assert not (tmp_path / "fast.mp4.cobs-mdat.tmp").exists()
    proc, info = run_json("inspect", out, "--json")
    assert proc.returncode == 0
    assert info["faststart"] is True
    assert info["validation_ok"] is True
    assert info["samples"] == payload["frames"]
    if have_ffprobe():
        assert int(ffprobe(out)["streams"][0]["nb_frames"]) == payload["frames"]


def test_record_without_faststart_orders_mdat_before_moov(tmp_path):
    out = tmp_path / "plain.mp4"
    payload = _record(out, "--frames", "20", "--quiet")
    boxes = [t for t, _, _ in top_level_boxes(out)]
    assert boxes[0] == "ftyp"
    assert boxes.index("mdat") < boxes.index("moov")
    assert payload["faststart"] is False


def test_record_region_crops_to_scaled_region(tmp_path):
    out = tmp_path / "region.mp4"
    payload = _record(out, "--frames", "24", "--region", "0,0,400,300", "--quiet")
    scale = payload["width"] // 400
    assert scale in (1, 2), f"unexpected DPR scale {scale} (width={payload['width']})"
    assert payload["width"] == 400 * scale and payload["height"] == 300 * scale
    proc, info = run_json("inspect", out, "--json")
    assert proc.returncode == 0
    assert info["width"] == 400 * scale and info["height"] == 300 * scale
    assert info["validation_ok"] is True
    if have_ffprobe():
        v = ffprobe(out)["streams"][0]
        assert int(v["width"]) == 400 * scale and int(v["height"]) == 300 * scale


def test_record_max_width_downscale(tmp_path):
    out = tmp_path / "small.mp4"
    payload = _record(out, "--frames", "20", "--max-width", "640", "--quiet")
    assert payload["width"] == 640
    assert payload["height"] % 2 == 0
    proc, info = run_json("inspect", out, "--json")
    assert info["width"] == 640 and info["height"] == payload["height"]
    assert info["validation_ok"] is True


def test_record_explicit_bitrate_is_used(tmp_path):
    out = tmp_path / "br.mp4"
    payload = _record(out, "--frames", "20", "--bitrate", "800k", "--quiet")
    assert payload["target_bitrate_bps"] == 800000
    proc, info = run_json("inspect", out, "--json")
    # the encoder should stay near the requested average for screen content
    assert info["bitrate_bps"] < 3_000_000


def test_record_quality_changes_the_target_bitrate(tmp_path):
    import re

    def target(quality):
        out = tmp_path / f"plan-{quality}.mp4"
        p = subprocess.run([str(BIN), "record", "-o", str(out), "--region", "0,0,500,400",
                            "--frames", "1", "--quality", quality],
                           capture_output=True, text=True, timeout=120)
        assert p.returncode == 0, p.stderr
        m = re.search(r"([0-9.]+) Mbps", p.stderr)
        assert m is not None, p.stderr
        return float(m.group(1))

    low = target("low")
    medium = target("medium")
    high = target("high")
    ultra = target("ultra")
    assert low < medium < high < ultra
    assert ultra > low * 2


def test_record_duration_limit(tmp_path):
    out = tmp_path / "dur.mp4"
    payload = _record(out, "--frames", "1000000", "--duration", "1.5", "--fps", "30", "--quiet")
    assert 0.9 <= payload["elapsed_s"] < 6.0
    assert payload["duration_s"] >= 0.8
    assert payload["frames"] >= 8
    assert out.exists()


def test_record_overwrite_protection_and_flag(tmp_path):
    out = tmp_path / "keep.mp4"
    _record(out, "--frames", "12", "--quiet")
    size_before = out.stat().st_size
    proc, payload = run_json("record", "-o", out, "--frames", "12", "--json", "--quiet")
    assert proc.returncode == 2
    assert payload["ok"] is False
    assert "exists" in proc.stderr
    assert out.stat().st_size == size_before
    payload = _record(out, "--frames", "15", "--overwrite", "--quiet")
    assert payload["frames"] >= 15
    assert out.stat().st_size > payload["bytes"]


def test_record_unwritable_output_fails_cleanly(tmp_path):
    out = tmp_path / "missing-dir" / "clip.mp4"
    proc, payload = run_json("record", "-o", out, "--frames", "10", "--json")
    assert proc.returncode == 2
    assert payload["ok"] is False
    assert "cannot create the output file" in proc.stderr


def test_record_no_cursor_and_custom_keyint(tmp_path):
    out = tmp_path / "keyint.mp4"
    payload = _record(out, "--frames", "40", "--no-cursor", "--keyint", "10", "--quiet")
    # 40 frames with a 10-frame keyint must contain at least 3 keyframes
    assert payload["keyframes"] >= 3
    proc, info = run_json("inspect", out, "--json")
    assert info["keyframes"] == payload["keyframes"]


def test_record_sigint_finalizes_mp4(tmp_path):
    ensure_built()
    out = tmp_path / "sigint.mp4"
    proc = subprocess.Popen([str(BIN), "record", "-o", out, "--fps", "30", "--quiet", "--json"],
                            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    time.sleep(2.5)
    proc.send_signal(signal.SIGINT)
    stdout, stderr = proc.communicate(timeout=60)
    assert proc.returncode == 0, stderr
    payload = json.loads(stdout)
    assert payload["ok"] is True
    assert payload["frames"] >= 5
    assert out.exists()
    proc2, info = run_json("inspect", out, "--json")
    assert proc2.returncode == 0 and info["validation_ok"] is True
    assert info["samples"] == payload["frames"]


def test_record_permission_denied_negative(tmp_path):
    out = tmp_path / "denied.mp4"
    proc, payload = run_json("record", "-o", out, "--frames", "10", "--json",
                             env={"COBS_FORCE_NO_PERMISSION": "1"})
    assert proc.returncode == 3
    assert payload is not None and payload["ok"] is False
    assert "permission" in proc.stderr.lower()
    assert not out.exists()
    # same denial path for streaming
    proc2 = run_cobs("stream", "--url", "rtmp://127.0.0.1:1/live", "--frames", "10",
                     env={"COBS_FORCE_NO_PERMISSION": "1"})
    assert proc2.returncode == 3
    assert "permission" in proc2.stderr.lower()


def test_record_a_window(tmp_path):
    proc, payload = run_json("list", "windows", "--json")
    assert proc.returncode == 0
    onscreen = [w for w in payload["windows"] if w.get("onscreen") and w["id"] > 100]
    if not onscreen:
        pytest.skip("no on-screen window available to capture")
    win = max(onscreen, key=lambda w: w["width"] * w["height"])
    out = tmp_path / "window.mp4"
    proc, payload = run_json("record", "-o", out, "--window", str(win["id"]), "--frames", "20",
                             "--max-width", "1280", "--json", "--quiet")
    if proc.returncode != 0:
        pytest.skip(f"window {win['id']} not capturable right now: {proc.stderr.strip()}")
    assert payload["ok"] is True
    assert payload["width"] <= 1280 and payload["height"] <= 1280
    proc2, info = run_json("inspect", out, "--json")
    assert proc2.returncode == 0
    assert info["validation_ok"] is True
    assert info["width"] == payload["width"]
    if have_ffprobe():
        v = ffprobe(out)["streams"][0]
        assert v["codec_name"] == "h264"
        assert int(v["width"]) == payload["width"]


def test_record_output_is_playable_by_ffmpeg(tmp_path):
    if not have_ffprobe():
        pytest.skip("ffmpeg not installed")
    out = tmp_path / "play.mp4"
    payload = _record(out, "--frames", "30", "--faststart", "--quiet")
    # decode every frame to null: any H.264/muxer corruption makes ffmpeg fail
    dec = subprocess.run(["ffmpeg", "-v", "error", "-i", str(out), "-f", "null", "-"],
                         capture_output=True, text=True, timeout=120)
    assert dec.returncode == 0, dec.stderr
    assert dec.stderr.strip() == "", dec.stderr
    assert payload["frames"] >= 30
