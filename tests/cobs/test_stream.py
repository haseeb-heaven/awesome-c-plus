"""End-to-end RTMP broadcasting tests against a local ingest server."""
import socket
import struct
import sys

import pytest

from cobs_util import LOCKED_REASON, count_frames_ffprobe, ffprobe, have_ffprobe, run_cobs, run_json, screen_locked
from rtmp_server import RtmpTestServer

pytestmark = [pytest.mark.skipif(sys.platform != "darwin", reason="cobs is macOS-only (ScreenCaptureKit/AVFoundation)"),
              pytest.mark.skipif(screen_locked(), reason=LOCKED_REASON)]


def _flv_tags(path):
    data = open(path, "rb").read()
    assert data[:3] == b"FLV"
    assert data[4] & 0x01 == 1, "FLV header must flag video"
    header_end = struct.unpack(">I", data[5:9])[0]
    assert header_end == 9
    pos = header_end + 4  # FLV header + PreviousTagSize0
    tags = []
    while pos + 11 <= len(data):
        ttype = data[pos]
        size = int.from_bytes(data[pos + 1:pos + 4], "big")
        ts = int.from_bytes(data[pos + 4:pos + 7], "big") | (data[pos + 7] << 24)
        payload = data[pos + 11:pos + 11 + size]
        tags.append((ttype, ts, payload))
        pos += 11 + size + 4
    return tags


def test_stream_publishes_real_h264_over_rtmp(tmp_path):
    srv = RtmpTestServer()
    srv.flv_path = str(tmp_path / "ingest.flv")
    port = srv.start()
    try:
        proc, payload = run_json("stream", "--url", f"rtmp://127.0.0.1:{port}/live",
                                 "--key", "cobs-test", "--frames", "45", "--fps", "30",
                                 "--max-width", "1280", "--json", "--quiet", timeout=180)
    finally:
        srv.stop()
    assert proc.returncode == 0, proc.stderr + proc.stdout
    assert payload is not None and payload["ok"] is True
    assert payload["frames"] >= 45
    assert payload["keyframes"] >= 1
    assert srv.error is None, srv.error

    # RTMP session: connect(connect) -> createStream -> publish
    assert srv.app == "live"
    assert srv.stream_key == "cobs-test"
    for cmd in ("connect", "createStream", "publish"):
        assert cmd in srv.commands, srv.commands

    # AVC sequence header first, then a keyframe
    assert srv.seq_header is not None
    assert srv.seq_header[0] == 0x17 and srv.seq_header[1] == 0x00
    assert srv.video_messages >= payload["frames"] + 1  # + sequence header
    assert srv.video_bytes > 5000

    flv = tmp_path / "ingest.flv"
    assert flv.exists() and flv.stat().st_size > 10_000
    tags = _flv_tags(flv)
    assert all(t[0] == 9 for t in tags), "only video tags are expected"
    assert tags[0][2][0] == 0x17 and tags[0][2][1] == 0x00, "first tag is the AVC sequence header"
    assert tags[1][2][0] == 0x17 and tags[1][2][1] == 0x01, "first frame tag is a keyframe"
    timestamps = [t[1] for t in tags[1:]]
    assert timestamps == sorted(timestamps), "FLV timestamps must be monotonic"
    assert timestamps[-1] > 300

    if have_ffprobe():
        data = ffprobe(flv)
        v = data["streams"][0]
        assert v["codec_name"] == "h264"
        assert v["profile"] == "High"
        assert int(v["width"]) == payload["width"]
        assert int(v["height"]) == payload["height"]
        assert count_frames_ffprobe(flv) == payload["frames"]


def test_stream_default_key_is_live(tmp_path):
    srv = RtmpTestServer()
    srv.flv_path = str(tmp_path / "ingest.flv")
    port = srv.start()
    try:
        proc, payload = run_json("stream", "--url", f"rtmp://127.0.0.1:{port}/app",
                                 "--frames", "15", "--max-width", "640", "--json", "--quiet")
    finally:
        srv.stop()
    assert proc.returncode == 0, proc.stderr
    assert payload["ok"] is True
    assert srv.stream_key == "live"
    assert srv.app == "app"
    assert srv.seq_header is not None


def _free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def test_stream_connection_refused():
    port = _free_port()
    proc, payload = run_json("stream", "--url", f"rtmp://127.0.0.1:{port}/live", "--frames", "10",
                             "--json", "--quiet")
    assert proc.returncode == 5
    assert payload is not None and payload["ok"] is False
    assert "cannot connect" in proc.stderr


def test_stream_publish_rejected(tmp_path):
    srv = RtmpTestServer(reject_publish="NetStream.Publish.BadName")
    srv.flv_path = str(tmp_path / "ingest.flv")
    port = srv.start()
    try:
        proc, payload = run_json("stream", "--url", f"rtmp://127.0.0.1:{port}/live",
                                 "--key", "taken", "--frames", "10", "--json", "--quiet")
    finally:
        srv.stop()
    assert proc.returncode == 5
    assert payload["ok"] is False
    assert "publish refused" in proc.stderr
    assert "NetStream.Publish.BadName" in proc.stderr


def test_stream_connect_rejected(tmp_path):
    srv = RtmpTestServer(reject_connect=True)
    port = srv.start()
    try:
        proc, payload = run_json("stream", "--url", f"rtmp://127.0.0.1:{port}/live", "--frames", "10",
                                 "--json", "--quiet")
    finally:
        srv.stop()
    assert proc.returncode == 5
    assert payload["ok"] is False
    assert "rejected connect" in proc.stderr
    assert "NetConnection.Connect.Rejected" in proc.stderr


def test_stream_requires_permission(tmp_path):
    srv = RtmpTestServer()
    port = srv.start()
    try:
        proc = run_cobs("stream", "--url", f"rtmp://127.0.0.1:{port}/live", "--frames", "10",
                        env={"COBS_FORCE_NO_PERMISSION": "1"})
    finally:
        srv.stop()
    assert proc.returncode == 3
    assert "permission" in proc.stderr.lower()
