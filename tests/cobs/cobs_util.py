"""Shared helpers for the cobs end-to-end tests."""
import json
import os
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "cobs"
BIN = PROJECT / "bin" / "cobs"


def ensure_built():
    if not BIN.exists():
        subprocess.run(["bash", "build.sh"], cwd=PROJECT, check=True,
                       stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    return BIN


def run_cobs(*args, timeout=180, env=None, input_text=None):
    ensure_built()
    full_env = dict(os.environ)
    if env:
        full_env.update(env)
    return subprocess.run([str(BIN), *[str(a) for a in args]],
                          capture_output=True, text=True, timeout=timeout,
                          env=full_env, input=input_text)


def run_json(*args, timeout=180, env=None):
    proc = run_cobs(*args, timeout=timeout, env=env)
    payload = None
    text = proc.stdout.strip()
    if text:
        try:
            payload = json.loads(text)
        except json.JSONDecodeError:
            payload = None
    return proc, payload


def have_ffprobe():
    return shutil.which("ffprobe") is not None


def ffprobe(path, *extra):
    """Returns the parsed ffprobe JSON streams/format for a media file."""
    cmd = ["ffprobe", "-v", "error", "-print_format", "json", "-show_format", "-show_streams", str(path)]
    if extra:
        cmd.extend(extra)
    out = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    if out.returncode != 0:
        raise AssertionError(f"ffprobe failed: {out.stderr}")
    return json.loads(out.stdout)


def count_frames_ffprobe(path):
    cmd = ["ffprobe", "-v", "error", "-count_frames", "-select_streams", "v:0",
           "-show_entries", "stream=nb_read_frames", "-of", "json", str(path)]
    out = subprocess.run(cmd, capture_output=True, text=True, timeout=180)
    if out.returncode != 0:
        raise AssertionError(f"ffprobe failed: {out.stderr}")
    data = json.loads(out.stdout)
    return int(data["streams"][0]["nb_read_frames"])


def parse_boxes(data: bytes, start=0, end=None):
    """Yields (type, offset, size, payload_offset) for boxes in a buffer."""
    if end is None:
        end = len(data)
    pos = start
    while pos + 8 <= end:
        size = int.from_bytes(data[pos:pos + 4], "big")
        btype = data[pos + 4:pos + 8].decode("latin-1")
        hdr = 8
        if size == 1:
            size = int.from_bytes(data[pos + 8:pos + 16], "big")
            hdr = 16
        elif size == 0:
            size = end - pos
        if size < hdr or pos + size > end:
            break
        yield btype, pos, size, pos + hdr
        pos += size


def top_level_boxes(path):
    data = Path(path).read_bytes()
    return [(t, off, size) for t, off, size, _ in parse_boxes(data)]


def wait_for(predicate, timeout=20.0, interval=0.2):
    deadline = time.time() + timeout
    while time.time() < deadline:
        value = predicate()
        if value:
            return value
        time.sleep(interval)
    return None

def screen_locked():
    """True when the macOS login session is locked (no visible compositor)."""
    if sys.platform != "darwin":
        return False
    import plistlib
    try:
        out = subprocess.run(["ioreg", "-n", "Root", "-d1", "-a"],
                             capture_output=True, timeout=5).stdout
        return bool(plistlib.loads(out).get("CGSSessionScreenIsLocked"))
    except Exception:
        return False


LOCKED_REASON = "macOS session is locked (CGSSessionScreenIsLocked); needs a visible desktop"
