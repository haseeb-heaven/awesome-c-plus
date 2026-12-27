"""CLI surface, selftest, source enumeration and argument validation for cobs."""
import json
import subprocess

import sys
import pytest

from cobs_util import BIN, LOCKED_REASON, PROJECT, ensure_built, run_cobs, run_json, screen_locked

if sys.platform != "darwin":
    pytest.skip("cobs is macOS-only", allow_module_level=True)


def _need_desktop():
    if screen_locked():
        pytest.skip(LOCKED_REASON)


def test_version():
    proc = run_cobs("--version")
    assert proc.returncode == 0
    assert proc.stdout.strip() == "cobs 1.0.0"


def test_help_lists_commands_and_exit_codes():
    proc = run_cobs("--help")
    assert proc.returncode == 0
    out = proc.stdout
    for needle in ("Usage:", "cobs record", "cobs stream", "cobs list", "cobs inspect",
                   "cobs gui", "--selftest", "--faststart", "Exit codes"):
        assert needle in out, needle


def test_no_arguments_is_a_usage_error():
    proc = run_cobs()
    assert proc.returncode == 1
    assert "Usage:" in proc.stderr


def test_unknown_command():
    proc = run_cobs("transcode")
    assert proc.returncode == 1
    assert "unknown command" in proc.stderr


def test_gui_help():
    proc = run_cobs("gui", "--help")
    assert proc.returncode == 0
    assert "cobs gui" in proc.stdout


def test_selftest_passes():
    proc = run_cobs("--selftest", timeout=180)
    assert proc.returncode == 0, proc.stdout + proc.stderr
    assert "[ok] mp4 synthetic mux + inspect round-trip" in proc.stdout
    assert "[ok] mp4 --faststart places moov before mdat" in proc.stdout
    assert "[ok] VideoToolbox H.264 encode of synthetic frames" in proc.stdout
    assert "selftest: 5/5 passed" in proc.stdout


def test_selftest_json():
    proc, payload = run_json("--selftest", "--json", timeout=180)
    assert proc.returncode == 0
    assert payload is not None
    assert payload["ok"] is True
    assert payload["passed"] == payload["total"] >= 5
    assert payload["encode_ms"] > 0
    names = [c["name"] for c in payload["checks"]]
    assert any("VideoToolbox" in n for n in names)


def test_list_displays_json():
    _need_desktop()
    proc, payload = run_json("list", "displays", "--json")
    assert proc.returncode == 0
    assert payload["ok"] is True
    displays = payload["displays"]
    assert len(displays) >= 1
    d = displays[0]
    assert d["id"] > 0
    assert d["width"] >= 16 and d["height"] >= 16
    assert d["points_w"] >= 16 and d["points_h"] >= 16
    assert d["scale"] >= 1.0
    assert isinstance(d["main"], bool)
    assert "name" in d


def test_list_displays_table():
    _need_desktop()
    proc = run_cobs("list")
    assert proc.returncode == 0
    assert "ID" in proc.stdout and "Scale" in proc.stdout
    assert "Points" in proc.stdout


def test_list_windows_json():
    _need_desktop()
    proc, payload = run_json("list", "windows", "--json")
    assert proc.returncode == 0
    assert payload["ok"] is True
    assert isinstance(payload["windows"], list)
    for w in payload["windows"]:
        assert w["id"] > 0
        assert w["width"] >= 48 and w["height"] >= 48
        assert "app" in w and "title" in w


def test_list_windows_table():
    _need_desktop()
    proc = run_cobs("list", "windows")
    assert proc.returncode == 0
    assert "App" in proc.stdout and "Title" in proc.stdout


def test_list_rejects_bad_argument():
    proc = run_cobs("list", "bogus")
    assert proc.returncode == 1
    assert "unknown list argument" in proc.stderr


@pytest.mark.parametrize("args,expect", [
    (["record"], "record needs -o"),
    (["record", "-o", "x.mp4", "--fps", "0"], "--fps must be"),
    (["record", "-o", "x.mp4", "--fps", "121"], "--fps must be"),
    (["record", "-o", "x.mp4", "--fps", "abc"], "--fps must be"),
    (["record", "-o", "x.mp4", "--quality", "cinema"], "--quality must be"),
    (["record", "-o", "x.mp4", "--bitrate", "10"], "--bitrate must be"),
    (["record", "-o", "x.mp4", "--bitrate", "9999g"], "--bitrate must be"),
    (["record", "-o", "x.mp4", "--region", "1,2,3"], "--region must be"),
    (["record", "-o", "x.mp4", "--max-width", "20"], "--max-width must be"),
    (["record", "-o", "x.mp4", "--keyint", "0"], "--keyint must be"),
    (["record", "-o", "x.mp4", "--profile", "baseline"], "--profile must be"),
    (["record", "-o", "x.mp4", "--duration", "-3"], "--duration must be"),
    (["record", "-o", "x.mp4", "--frames", "0"], "--frames must be"),
    (["record", "-o", "x.mp4", "--bogus"], "unknown option"),
    (["record", "-o", "x.mp4", "--window", "Safari", "--region", "0,0,10,10"], "cannot be combined"),
    (["stream"], "stream needs --url"),
    (["stream", "--url", "http://example.com/live"], "rtmp://"),
    (["stream", "--url", "rtmp://example.com:notaport/live"], "invalid port"),
    (["stream", "--url", "rtmp:///live"], "no host"),
    (["inspect"], "inspect needs an MP4 path"),
    (["inspect", "a.mp4", "b.mp4"], "inspect takes one file"),
    (["inspect", "--nope", "a.mp4"], "unknown inspect option"),
])
def test_bad_arguments_are_rejected(args, expect):
    proc = run_cobs(*args)
    assert proc.returncode == 1, (args, proc.returncode, proc.stderr)
    assert expect in proc.stderr, (args, proc.stderr)


def test_bad_arguments_json_mode():
    proc, payload = run_json("record", "--fps", "0", "--json")
    assert proc.returncode == 1
    assert payload is not None and payload["ok"] is False
    assert payload["exit"] == 1


def test_region_outside_display_is_rejected(tmp_path):
    _need_desktop()
    out = tmp_path / "r.mp4"
    proc = run_cobs("record", "-o", out, "--region", "0,0,99999,99999", "--json")
    assert proc.returncode == 1
    assert "outside the display" in proc.stderr
    assert not out.exists()


def test_unknown_display_is_rejected(tmp_path):
    _need_desktop()
    out = tmp_path / "d.mp4"
    proc = run_cobs("record", "-o", out, "--display", "424242", "--json")
    assert proc.returncode == 1
    assert "not found" in proc.stderr
    assert not out.exists()


def test_unknown_window_is_rejected(tmp_path):
    _need_desktop()
    out = tmp_path / "w.mp4"
    proc = run_cobs("record", "-o", out, "--window", "definitely-not-a-window-xyz", "--json")
    assert proc.returncode == 1
    assert "no on-screen window matches" in proc.stderr
    assert not out.exists()


def test_inspect_missing_file(tmp_path):
    proc = run_cobs("inspect", tmp_path / "nope.mp4")
    assert proc.returncode == 2
    assert "cannot open file" in proc.stderr


def test_inspect_garbage_file(tmp_path):
    junk = tmp_path / "junk.mp4"
    junk.write_text("not an mp4, just some text")
    proc, payload = run_json("inspect", junk, "--json")
    assert proc.returncode == 2
    assert payload["ok"] is False
    assert "moov" in payload["error"] or "small" in payload["error"]


def test_inspect_truncated_mp4(tmp_path):
    # a real mp4 header without a moov atom
    truncated = tmp_path / "cut.mp4"
    truncated.write_bytes(bytes.fromhex("000000186674797069736f6d0000020069736f6d") +
                          bytes.fromhex("000000086d646174"))
    proc = run_cobs("inspect", truncated)
    assert proc.returncode == 2
    assert "moov" in proc.stderr


def test_binary_is_a_macos_release_build():
    ensure_built()
    out = subprocess.run(["file", str(BIN)], capture_output=True, text=True)
    assert "Mach-O" in out.stdout
    assert "arm64" in out.stdout
    release = PROJECT / "dist" / "cobs-macos-arm64"
    assert release.exists(), "dist/cobs-macos-arm64 must be built by build.sh --release"
