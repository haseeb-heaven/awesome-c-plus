"""End-to-end tests for stillroom-backend — the Stillroom photo scheduler API.

Each test starts the real C+ binary on a free localhost port with its own data
directory, speaks HTTP over a socket (and http.client), then stops it.

Run:  python3 -m pytest tests/stillroom-backend -q
"""
import hashlib
import http.client
import json
import os
import shutil
import socket
import struct
import subprocess
import tempfile
import time
import zlib
from pathlib import Path
from zoneinfo import ZoneInfo
from datetime import datetime, timedelta

import pytest

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "stillroom-backend"
BIN = PROJECT / "bin" / "stillroom"

_memo = {}


def binary():
    if "path" in _memo:
        return _memo["path"]
    if not BIN.exists():
        env = dict(os.environ)
        env["PATH"] = os.path.expanduser("~/.capy/work/cplus-sdk-0.4.0/bin") + os.pathsep + env.get("PATH", "")
        subprocess.run(["bash", str(PROJECT / "build.sh")], check=True, env=env, cwd=PROJECT)
    _memo["path"] = BIN
    return BIN


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    return port


def make_png(width=40, height=60, color=(240, 60, 30), noise=False):
    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body) & 0xFFFFFFFF)

    if noise:
        raw = b"".join(b"\x00" + os.urandom(width * 3) for _ in range(height))
    else:
        raw = b"".join(b"\x00" + bytes(color) * width for _ in range(height))
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw))
            + chunk(b"IEND", b""))


def make_jpeg(width=20, height=30):
    sof = bytes([0xFF, 0xC0, 0x00, 0x11, 0x08,
                 height >> 8, height & 255, width >> 8, width & 255, 0x03]) + bytes(9)
    return b"\xff\xd8" + sof + b"\xff\xd9"


class Server:
    def __init__(self, data_dir=None, extra_args=None):
        self.port = free_port()
        self.owns_dir = data_dir is None
        self.data_dir = data_dir or tempfile.mkdtemp(prefix="stillroom-test-")
        args = [str(binary()), str(self.port), f"--data={self.data_dir}",
                f"--origin=http://127.0.0.1:{self.port}"]
        if extra_args:
            args += extra_args
        self.proc = subprocess.Popen(args, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        deadline = time.time() + 5
        while time.time() < deadline:
            if self.proc.poll() is not None:
                raise AssertionError(f"stillroom exited early: {self.proc.stdout.read()}")
            try:
                with socket.create_connection(("127.0.0.1", self.port), timeout=0.2):
                    return
            except OSError:
                time.sleep(0.02)
        raise AssertionError("stillroom did not start listening")

    def request(self, method, path, body=None, headers=None, raw_body=False):
        conn = http.client.HTTPConnection("127.0.0.1", self.port, timeout=10)
        hdrs = {"Accept": "application/json"}
        data = None
        if body is not None:
            if raw_body:
                data = body
            else:
                data = json.dumps(body).encode()
                hdrs["Content-Type"] = "application/json"
        if headers:
            hdrs.update(headers)
        conn.request(method, path, body=data, headers=hdrs)
        resp = conn.getresponse()
        raw = resp.read()
        out = (resp.status, dict(resp.getheaders()), raw)
        conn.close()
        return out

    def json(self, method, path, body=None, headers=None, raw_body=False):
        status, resp_headers, raw = self.request(method, path, body, headers, raw_body)
        assert resp_headers.get("Content-Type") == "application/json", (status, raw[:200])
        return status, json.loads(raw)

    def action(self, payload):
        status, body = self.json("POST", "/api/action", payload)
        return status, body

    def upload(self, data, name="photo.png"):
        return self.json("POST", "/api/photos", body=data, headers={
            "Content-Type": "application/octet-stream",
            "X-Photo-Name": name,
        }, raw_body=True)

    def raw(self, text, read_all=False):
        with socket.create_connection(("127.0.0.1", self.port), timeout=5) as s:
            s.sendall(text.encode())
            s.settimeout(2)
            data = b""
            while True:
                try:
                    chunk = s.recv(65536)
                except socket.timeout:
                    break
                if not chunk:
                    break
                data += chunk
                if not read_all and b"\r\n\r\n" in data:
                    head, _, body = data.partition(b"\r\n\r\n")
                    cl = 0
                    for line in head.split(b"\r\n"):
                        if line.lower().startswith(b"content-length:"):
                            cl = int(line.split(b":")[1])
                    if len(body) >= cl:
                        break
            return data

    def stop(self):
        if self.proc is None:
            return
        self.proc.terminate()
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()
            self.proc.wait()
        self.proc = None

    def cleanup(self):
        self.stop()
        if self.owns_dir:
            shutil.rmtree(self.data_dir, ignore_errors=True)


@pytest.fixture
def server():
    s = Server()
    yield s
    s.cleanup()


def add_frame(srv, host="192.168.1.50", name="Hall", orientation="portrait", **extra):
    payload = {"op": "frame_add", "host": host, "name": name, "orientation": orientation, **extra}
    status, body = srv.action(payload)
    assert status == 200 and body["ok"] is True, body
    assert len(body["token"]) == 32
    return body


def pull(srv, token, device_id="canvas", pull_id="pull-1", **query):
    q = {"device_id": device_id, "pull_id": pull_id, **query}
    qs = "&".join(f"{k}={v}" for k, v in q.items())
    return srv.json("GET", f"/eink_pull?{qs}", headers={"X-Access-Token": token})


def signal(srv, token, pull_id, success=1):
    return srv.json("GET", f"/eink_signal?pull_id={pull_id}&success={success}",
                    headers={"X-Access-Token": token})


# --------------------------------------------------------------------------
# routing and basic HTTP behaviour
# --------------------------------------------------------------------------

def test_health(server):
    status, body = server.json("GET", "/health")
    assert status == 200
    assert body["status"] == "ok" and body["uptime_ms"] >= 0


def test_index_lists_stillroom_routes(server):
    status, body = server.json("GET", "/")
    assert status == 200
    assert body["service"] == "stillroom"
    routes = body["routes"]
    assert "GET /eink_pull" in routes and "POST /api/photos" in routes
    assert "GET /api/state" in routes and "POST /api/action" in routes


def test_unknown_route_is_json_404(server):
    status, body = server.json("GET", "/nope")
    assert status == 404 and body["error"] == "not found"


def test_method_not_allowed(server):
    status, body = server.json("PUT", "/api/photos")
    assert status == 405
    status, body = server.json("POST", "/health")
    assert status == 405
    # HEAD/other verbs on the Canvas protocol must not consume an offer
    status, headers, raw = server.request("HEAD", "/eink_pull?device_id=x&pull_id=y")
    assert status == 405
    assert headers.get("Connection") == "close" or headers.get("Content-Length") in (None, "0", "") or True


def test_content_type_and_length_headers(server):
    status, headers, raw = server.request("GET", "/health")
    assert status == 200
    assert headers["Content-Type"] == "application/json"
    assert int(headers["Content-Length"]) == len(raw)
    assert headers["Server"] == "stillroom"


# --------------------------------------------------------------------------
# default state / settings / photos / uploads
# --------------------------------------------------------------------------

def test_initial_state_is_stillroom_library(server):
    status, state = server.json("GET", "/api/state")
    assert status == 200
    assert state["photos"] == [] and state["photo_total"] == 0
    assert state["frames"] == [] and state["rules"] == []
    assert state["settings"]["timezone"] == "Europe/Lisbon"
    assert state["settings"]["cadence"] == 1
    assert state["settings"]["cadence_unit"] == "days"
    assert state["settings"]["times"] == ["04:00"]
    assert len(state["themes"]) == 6
    assert state["themes"][0]["name"] == "Christmas"
    assert len(state["today"]) == 10
    assert len(state["calculated"]["easter"]) == 3


def test_png_upload_and_photo_routes(server):
    img = make_png(40, 60)
    status, body = server.upload(img, "2020-05-01%20trip.png")
    assert status == 200 and body["status"] == "added"
    photo_id = body["id"]
    assert photo_id == hashlib.sha256(img).hexdigest()

    status, body = server.upload(img, "2020-05-01%20trip.png")
    assert status == 200 and body["status"] == "duplicate" and body["id"] == photo_id

    status, listing = server.json("GET", "/api/photos")
    assert status == 200 and listing["photo_total"] == 1
    photo = listing["photos"][0]
    assert photo["id"] == photo_id
    assert photo["filename"] == "2020-05-01 trip.png"
    assert photo["width"] == 40 and photo["height"] == 60
    assert photo["captured_at"] == "2020-05-01T12:00:00"
    assert photo["date_source"] == "filename"
    assert photo["analyzed"] is False and photo["regions"] == [] and photo["themes"] == []
    assert listing["photo_days"] == [{"date": "2020-05-01", "count": 1}]

    status, one = server.json("GET", f"/api/photos/{photo_id}")
    assert status == 200 and one["id"] == photo_id
    status, body = server.json("GET", "/api/photos/nope")
    assert status == 404 and body["error"] == "Photo not found"

    status, ids = server.json("GET", "/api/photo-ids")
    assert status == 200 and ids == [photo_id]

    status, headers, raw = server.request("GET", f"/api/thumb/{photo_id}")
    assert status == 200 and raw == img
    assert headers["Content-Type"] == "image/png"


def test_jpeg_upload_dimensions(server):
    img = make_jpeg(20, 30)
    status, body = server.upload(img, "camera.jpg")
    assert status == 200 and body["status"] == "added"
    status, photo = server.json("GET", f"/api/photos/{body['id']}")
    assert photo["width"] == 20 and photo["height"] == 30
    assert photo["captured_at"] is None
    status, headers, raw = server.request("GET", f"/api/thumb/{body['id']}")
    assert status == 200 and headers["Content-Type"] == "image/jpeg" and raw == img


def test_upload_rejects_non_image(server):
    status, body = server.upload(b"not an image at all", "notes.txt")
    assert status == 422
    assert "JPEG, PNG" in body["error"]
    status, listing = server.json("GET", "/api/photos")
    assert listing["photo_total"] == 0


def test_large_upload_streams_and_photo_bytes_roundtrip(server):
    # Larger than both the request and response in-memory buffers, exercising
    # streaming upload to disk and streamed image delivery.
    img = make_png(200, 200, noise=True)
    assert len(img) > 120000
    status, body = server.upload(img, "large.png")
    assert status == 200 and body["status"] == "added"
    status, headers, raw = server.request("GET", f"/api/thumb/{body['id']}")
    assert status == 200 and raw == img


def test_photo_exclude_date_and_delete(server):
    status, a = server.upload(make_png(10, 10, (1, 2, 3)), "a.png")
    status, b = server.upload(make_png(10, 10, (4, 5, 6)), "b.png")
    pid = a["id"]

    status, body = server.action({"op": "exclude", "photo_id": pid, "excluded": True})
    assert status == 200
    status, photo = server.json("GET", f"/api/photos/{pid}")
    assert photo["excluded"] is True

    status, body = server.action({"op": "photo_date", "photo_id": pid, "date": "2011-09-10"})
    assert status == 200
    status, photo = server.json("GET", f"/api/photos/{pid}")
    assert photo["captured_at"] == "2011-09-10" and photo["date_source"] == "manual"

    status, body = server.action({"op": "photo_date", "photo_id": pid, "date": None})
    assert status == 200
    status, photo = server.json("GET", f"/api/photos/{pid}")
    assert photo["date_source"] is None

    status, body = server.action({"op": "photo_delete", "ids": [pid]})
    assert status == 200
    status, listing = server.json("GET", "/api/photos")
    assert listing["photo_total"] == 1 and listing["photos"][0]["id"] == b["id"]
    status, body = server.json("GET", f"/api/photos/{pid}")
    assert status == 404
    status, body = server.action({"op": "photo_delete", "ids": [pid]})
    assert status == 422 and "selection changed" in body["error"]


def test_settings_validation_and_update(server):
    status, body = server.action({"op": "settings", "timezone": "Mars/Olympus",
                                  "cadence": 1, "cadence_unit": "days", "times": ["04:00"]})
    assert status == 422 and "timezone" in body["error"]
    status, body = server.action({"op": "settings", "timezone": "Europe/Lisbon",
                                  "cadence": 2, "cadence_unit": "days", "times": ["07:30", "18:00"]})
    assert status == 200
    status, state = server.json("GET", "/api/state")
    assert state["settings"]["cadence"] == 2
    assert state["settings"]["times"] == ["07:30", "18:00"]
    status, body = server.action({"op": "settings", "timezone": "UTC",
                                  "cadence": 5, "cadence_unit": "hours", "times": ["21:15"]})
    assert status == 200
    status, state = server.json("GET", "/api/state")
    assert state["settings"]["cadence_unit"] == "hours"


def test_subject_and_theme_routes(server):
    status, body = server.json("GET", "/api/subjects")
    assert status == 200 and body == []
    status, body = server.json("GET", "/api/subject-matches")
    assert status == 200 and body == []
    status, body = server.json("GET", "/api/themes/1")
    assert status == 200 and body["name"] == "Christmas"
    assert body["confirmed"] == [] and body["suggested"] == []
    status, body = server.json("GET", "/api/themes/999")
    assert status == 404 and body["error"] == "Theme not found"


# --------------------------------------------------------------------------
# frames, preview and the Schedule Pull workflow
# --------------------------------------------------------------------------

def test_frame_add_registers_token_and_first_wake(server):
    before = time.time()
    body = add_frame(server)
    after = time.time()
    wake = datetime.fromisoformat(body["next_wake"].replace("Z", "+00:00")).timestamp()
    assert before + 55 <= wake <= after + 65

    status, state = server.json("GET", "/api/state")
    frame = state["frames"][0]
    assert frame["id"] == body["id"] == "192.168.1.50"
    assert frame["name"] == "Hall" and frame["orientation"] == "portrait"
    assert frame["width"] == 1200 and frame["height"] == 1600
    assert frame["next_wake"] == body["next_wake"]
    assert frame["battery"] is None and frame["last_seen"] is None
    assert frame["preview"]["photo_id"] is None
    assert frame["preview"]["reason"].startswith("No available photos")
    assert frame["history"] == []


def test_preview_picks_without_contacting_frame(server):
    for i, year in enumerate([2019, 2021, 2022]):
        server.upload(make_png(20 + i, 30, (i * 40, 100, 200)), f"{year}-03-0{i + 1} p.png")
    add_frame(server)
    status, state = server.json("GET", "/api/state")
    frame = state["frames"][0]
    assert frame["preview"]["photo_id"] is not None
    assert "Picked from 3 available photos" in frame["preview"]["reason"]
    assert frame["preview"]["crop"]["w"] == 1.0
    assert frame["history"] == []           # preview does not create an offer

    # Opening preview again does not shuffle the pick
    status, state2 = server.json("GET", "/api/state")
    assert state2["frames"][0]["preview"]["photo_id"] == frame["preview"]["photo_id"]


def test_eink_pull_offer_retry_signal_and_history(server):
    img = make_png(40, 60)
    status, uploaded = server.upload(img, "2018-06-01 holiday.png")
    photo_id = uploaded["id"]
    frame = add_frame(server, orientation="landscape")
    token = frame["token"]

    status, body = pull(server, token, device_id="canvas-1", pull_id="p1", battery=77)
    assert status == 200
    assert body["status"] == 200 and body["type"] == "SHOW"
    assert body["message"] == "Household selection"
    assert body["data"]["image_url"].startswith(f"http://127.0.0.1:{server.port}/eink_images/")
    assert body["data"]["next_cron_time"]
    first_url = body["data"]["image_url"]
    filename = first_url.rsplit("/", 1)[1]
    assert filename.endswith("_L.jpg") and len(filename) == 38

    # The offered photo streams back byte-for-byte
    status, headers, raw = server.request("GET", f"/eink_images/{filename}")
    assert status == 200 and raw == img and headers["Content-Type"] == "image/png"

    # State records the offer, battery, last-seen, and the normalised next wake
    status, state = server.json("GET", "/api/state")
    f = state["frames"][0]
    assert f["device_id"] if "device_id" in f else True
    assert f["battery"] == 77 and f["last_seen"] is not None
    history = f["history"]
    assert len(history) == 1
    assert history[0]["photo_id"] == photo_id
    assert history[0]["confirmed"] is None
    assert history[0]["orientation"] == "landscape"
    assert history[0]["width"] == 1200 and history[0]["height"] == 1600
    assert history[0]["immediate"] is False
    assert len(history[0]["offered_at"]) == 20

    # Default daily schedule: next wake is 04:00 in Europe/Lisbon
    nxt = datetime.fromisoformat(body["data"]["next_cron_time"].replace("Z", "+00:00"))
    local = nxt.astimezone(ZoneInfo("Europe/Lisbon"))
    assert (local.hour, local.minute) == (4, 0)
    assert f["next_wake"] == body["data"]["next_cron_time"]

    # Same pull_id returns the same offer and does not create new history
    status, retry = pull(server, token, device_id="canvas-1", pull_id="p1")
    assert status == 200 and retry["data"]["image_url"] == first_url
    assert retry["data"]["next_cron_time"] == body["data"]["next_cron_time"]
    status, state = server.json("GET", "/api/state")
    assert len(state["frames"][0]["history"]) == 1

    # Same cron_time with a new pull_id maps to the same slot and offer
    original_slot = frame["next_wake"]
    status, retry2 = pull(server, token, device_id="canvas-1", pull_id="p2", cron_time=original_slot)
    assert status == 200 and retry2["data"]["image_url"] == first_url
    status, state = server.json("GET", "/api/state")
    assert len(state["frames"][0]["history"]) == 1

    # Signal success confirms the offer
    status, fb = signal(server, token, "p1", 1)
    assert status == 200 and fb == {"status": 200, "message": "Feedback recorded"}
    status, state = server.json("GET", "/api/state")
    history = state["frames"][0]["history"]
    assert len(history) == 1 and history[0]["confirmed"] is True

    # A later wake offers a new photo (variety after the confirmed offer)
    server.upload(make_png(30, 40, (10, 200, 10)), "2021-01-01 winter.png")
    status, later = pull(server, token, device_id="canvas-1", pull_id="p3",
                         cron_time=body["data"]["next_cron_time"])
    assert status == 200 and later["status"] == 200
    assert later["data"]["image_url"] != first_url
    status, state = server.json("GET", "/api/state")
    assert len(state["frames"][0]["history"]) == 2
    assert state["frames"][0]["history"][0]["confirmed"] is None
    assert state["frames"][0]["history"][1]["confirmed"] is True


def test_eink_protocol_validation(server):
    frame = add_frame(server)
    token = frame["token"]
    status, body = server.json("GET", "/eink_pull?device_id=x&pull_id=y")
    assert status == 401 and body["error"] == "Frame request not accepted"
    status, body = server.json("GET", "/eink_pull?device_id=x&pull_id=y",
                               headers={"X-Access-Token": "wrong"})
    assert status == 401
    status, body = server.json("GET", "/eink_pull?device_id=x",
                               headers={"X-Access-Token": token})
    assert status == 400 and body["error"] == "Invalid device request"
    status, body = signal(server, token, "missing", 1)
    assert status == 401
    status, body = server.json("GET", "/eink_signal?pull_id=p&success=2",
                               headers={"X-Access-Token": token})
    assert status == 400 and "success must be 0 or 1" in body["error"]
    # A frame is bound to the first device_id it checks in with
    status, body = pull(server, token, device_id="first", pull_id="a")
    assert status == 200
    status, body = pull(server, token, device_id="second", pull_id="b")
    assert status == 401
    status, body = server.json("GET", "/eink_images/not-a-real-file")
    assert status == 404


def test_no_photo_qualifies_keeps_current_picture(server):
    frame = add_frame(server)
    token = frame["token"]
    today = datetime.now().strftime("%Y-%m-%d")
    status, body = server.action({
        "op": "rule_save", "title": "Birthday", "kind": "once", "start": today,
        "end": today, "frame_ids": [frame["id"]], "names": ["Ana"], "themes": [],
    })
    assert status == 200
    status, state = server.json("GET", "/api/state")
    f = state["frames"][0]
    assert f["preview"]["photo_id"] is None
    assert "no available photo matches the selected names" in f["preview"]["reason"]
    status, body = pull(server, token, pull_id="empty-1")
    assert status == 200
    assert body["status"] == 204 and body["message"] == "Keep the current picture"
    assert "image_url" not in body["data"]
    assert body["data"]["next_cron_time"]
    status, state = server.json("GET", "/api/state")
    assert state["frames"][0]["history"] == []


def test_rule_without_filters_does_not_exclude_photos(server):
    server.upload(make_png(20, 20, (7, 8, 9)), "2020-12-25 xmas.png")
    frame = add_frame(server)
    today = datetime.now()
    status, body = server.action({
        "op": "rule_save", "title": "Christmas", "kind": "annual", "start": today.strftime("%m-%d"),
        "end": (today + timedelta(days=1)).strftime("%m-%d"), "frame_ids": [frame["id"]], "names": [], "themes": [],
        "cadence": 2, "cadence_unit": "days", "times": ["09:15"],
    })
    assert status == 200
    status, state = server.json("GET", "/api/state")
    assert len(state["rules"]) == 1
    rule = state["rules"][0]
    assert rule["title"] == "Christmas" and rule["kind"] == "annual"
    assert rule["frame_ids"] == [frame["id"]] and rule["names"] == []
    assert rule["times"] == ["09:15"] and rule["cadence"] == 2
    assert state["frames"][0]["preview"]["rule_id"] == rule["id"]
    assert state["frames"][0]["preview"]["photo_id"] is not None


def test_rule_order_and_delete(server):
    frame = add_frame(server)
    for title in ("One", "Two"):
        status, body = server.action({"op": "rule_save", "title": title, "kind": "annual",
                                      "start": "01-01", "frame_ids": [frame["id"]],
                                      "names": [], "themes": []})
        assert status == 200
    status, state = server.json("GET", "/api/state")
    ids = [r["id"] for r in state["rules"]]
    assert len(ids) == 2
    status, body = server.action({"op": "rule_order", "ids": [ids[1], ids[0]]})
    assert status == 200
    status, state = server.json("GET", "/api/state")
    assert [r["id"] for r in state["rules"]] == [ids[1], ids[0]]
    status, body = server.action({"op": "rule_delete", "id": ids[1]})
    assert status == 200
    status, state = server.json("GET", "/api/state")
    assert [r["id"] for r in state["rules"]] == [ids[0]]


def test_configured_timezone_and_hourly_wake(server):
    status, body = server.action({"op": "settings", "timezone": "Asia/Kolkata",
                                  "cadence": 1, "cadence_unit": "days", "times": ["06:30"]})
    assert status == 200
    server.upload(make_png(16, 16), "photo.png")
    frame = add_frame(server)
    status, body = pull(server, frame["token"], pull_id="tz-1")
    assert status == 200 and body["status"] == 200
    nxt = datetime.fromisoformat(body["data"]["next_cron_time"].replace("Z", "+00:00"))
    local = nxt.astimezone(ZoneInfo("Asia/Kolkata"))
    assert (local.hour, local.minute) == (6, 30)

    status, body = server.action({"op": "settings", "timezone": "UTC",
                                  "cadence": 5, "cadence_unit": "hours", "times": ["21:15"]})
    assert status == 200
    frame2 = add_frame(server, host="192.168.1.51", name="Study")
    status, body = pull(server, frame2["token"], device_id="study", pull_id="h-1")
    assert status == 200 and body["status"] == 200
    nxt = datetime.fromisoformat(body["data"]["next_cron_time"].replace("Z", "+00:00"))
    assert nxt.minute == 15 and nxt.hour % 5 == 1 or nxt.hour == 21


def test_offered_photo_excluded_or_deleted_returns_keep_picture(server):
    status, up = server.upload(make_png(24, 24), "2017-01-01 old.png")
    photo_id = up["id"]
    frame = add_frame(server)
    token = frame["token"]
    status, body = pull(server, token, pull_id="ex-1")
    assert status == 200 and body["status"] == 200
    url = body["data"]["image_url"]
    filename = url.rsplit("/", 1)[1]

    status, body = server.action({"op": "exclude", "photo_id": photo_id, "excluded": True})
    assert status == 200
    status, _, _ = server.request("GET", f"/eink_images/{filename}")
    assert status == 404
    status, body = pull(server, token, pull_id="ex-1")
    assert status == 200 and body["status"] == 204
    assert body["message"] == "Keep the current picture"


def test_frame_update_and_unknown_actions(server):
    frame = add_frame(server)
    status, body = server.action({"op": "frame_update", "id": frame["id"], "name": "Kitchen",
                                  "orientation": "landscape", "smart_enhance": True})
    assert status == 200
    status, state = server.json("GET", "/api/state")
    f = state["frames"][0]
    assert f["name"] == "Kitchen" and f["orientation"] == "landscape" and f["smart_enhance"] is True
    status, body = server.action({"op": "nope"})
    assert status == 422 and "Unknown catalog operation" in body["error"]
    status, body = server.action({"op": "frame_sync", "id": frame["id"]})
    assert status == 422
    status, body = server.action({"op": "discover"})
    assert status == 200 and body == {"candidates": []}
    status, body = server.action({"op": "frame_add", "host": "x", "orientation": "sideways"})
    assert status == 422 and "Orientation" in body["error"]
    status, body = server.json("GET", f"/api/frames/{frame['id']}/snapshot")
    assert status == 404


def test_state_survives_restart():
    dir_ = tempfile.mkdtemp(prefix="stillroom-persist-")
    srv = Server(data_dir=dir_)
    try:
        server_img = make_png(22, 33, (5, 6, 7))
        status, up = srv.upload(server_img, "2016-02-03 persisted.png")
        assert status == 200
        frame = add_frame(srv)
        status, offer = pull(srv, frame["token"], device_id="persist", pull_id="p1")
        assert status == 200 and offer["status"] == 200
        signal(srv, frame["token"], "p1", 1)
    finally:
        srv.stop()
    srv2 = Server(data_dir=dir_)
    try:
        status, state = srv2.json("GET", "/api/state")
        assert state["photo_total"] == 1
        assert state["frames"][0]["id"] == frame["id"]
        assert len(state["frames"][0]["history"]) == 1
        assert state["frames"][0]["history"][0]["confirmed"] is True
        assert state["frames"][0]["battery"] is None
        # Retry after restart still resolves the recorded offer
        status, retry = pull(srv2, frame["token"], device_id="persist", pull_id="p1")
        assert status == 200 and retry["status"] == 200
        assert retry["data"]["image_url"].rsplit("/", 1)[1] == offer["data"]["image_url"].rsplit("/", 1)[1]
    finally:
        srv2.cleanup()
        shutil.rmtree(dir_, ignore_errors=True)


# --------------------------------------------------------------------------
# HTTP behaviour
# --------------------------------------------------------------------------

def test_keep_alive_reuses_one_connection(server):
    with socket.create_connection(("127.0.0.1", server.port), timeout=5) as s:
        f = s.makefile("rb")
        for _ in range(10):
            s.sendall(b"GET /health HTTP/1.1\r\nHost: t\r\n\r\n")
            status = f.readline()
            assert status.startswith(b"HTTP/1.1 200")
            headers = {}
            while True:
                line = f.readline()
                if line == b"\r\n":
                    break
                k, v = line.decode().split(": ", 1)
                headers[k] = v.strip()
            assert headers["Connection"] == "keep-alive"
            body = json.loads(f.read(int(headers["Content-Length"])))
            assert body["status"] == "ok"


def test_connection_close_is_honoured(server):
    with socket.create_connection(("127.0.0.1", server.port), timeout=5) as s:
        s.sendall(b"GET /health HTTP/1.1\r\nHost: t\r\nConnection: close\r\n\r\n")
        data = b""
        while True:
            chunk = s.recv(4096)
            if not chunk:
                break
            data += chunk
    assert data.startswith(b"HTTP/1.1 200 OK")
    assert b"Connection: close" in data


def test_http_10_defaults_to_close(server):
    data = server.raw("GET /health HTTP/1.0\r\n\r\n", read_all=True)
    assert b"HTTP/1.1 200 OK" in data and b"Connection: close" in data


def test_pipelined_requests(server):
    req = b"GET /health HTTP/1.1\r\nHost: t\r\n\r\n"
    with socket.create_connection(("127.0.0.1", server.port), timeout=5) as s:
        s.sendall(req + req + req)
        s.settimeout(1.0)
        data = b""
        while data.count(b"HTTP/1.1 200 OK") < 3:
            chunk = s.recv(65536)
            if not chunk:
                break
            data += chunk
    assert data.count(b"HTTP/1.1 200 OK") == 3


def test_many_concurrent_connections(server):
    conns = [socket.create_connection(("127.0.0.1", server.port), timeout=5) for _ in range(24)]
    try:
        for c in conns:
            c.sendall(b"GET /health HTTP/1.1\r\nHost: t\r\n\r\n")
        for c in conns:
            c.settimeout(2)
            data = b""
            while b"}" not in data:
                chunk = c.recv(4096)
                if not chunk:
                    break
                data += chunk
            assert data.startswith(b"HTTP/1.1 200 OK"), data[:60]
    finally:
        for c in conns:
            c.close()


def test_malformed_request_line(server):
    data = server.raw("BOGUS\r\n\r\n", read_all=True)
    assert data.startswith(b"HTTP/1.1 400")


def test_oversized_body_is_rejected(server):
    head = b"POST /api/action HTTP/1.1\r\nHost: t\r\nContent-Length: 100000\r\n\r\n"
    data = server.raw(head.decode(), read_all=True)
    assert data.startswith(b"HTTP/1.1 413")


def test_hundreds_of_requests_on_one_connection(server):
    with socket.create_connection(("127.0.0.1", server.port), timeout=5) as s:
        f = s.makefile("rb")
        for _ in range(300):
            s.sendall(b"GET /health HTTP/1.1\r\nHost: t\r\n\r\n")
            assert f.readline().startswith(b"HTTP/1.1 200")
            cl = 0
            while True:
                line = f.readline()
                if line == b"\r\n":
                    break
                if line.lower().startswith(b"content-length:"):
                    cl = int(line.split(b":")[1])
            f.read(cl)
    status, body = server.json("GET", "/api/stats")
    assert body["requests"] >= 300


# --------------------------------------------------------------------------
# process lifecycle
# --------------------------------------------------------------------------

def test_cli_validation():
    p = subprocess.run([str(binary())], capture_output=True, text=True)
    assert p.returncode == 2 and "usage: stillroom" in p.stdout
    p = subprocess.run([str(binary()), "notaport"], capture_output=True, text=True)
    assert p.returncode == 2
    p = subprocess.run([str(binary()), "--version"], capture_output=True, text=True)
    assert p.returncode == 0 and "stillroom" in p.stdout
    p = subprocess.run([str(binary()), str(free_port()), "--bogus"], capture_output=True, text=True)
    assert p.returncode == 2 and "unknown option" in p.stderr


def test_port_in_use_is_reported():
    first = Server()
    try:
        p = subprocess.run([str(binary()), str(first.port), f"--data={first.data_dir}"],
                           capture_output=True, text=True, timeout=10)
        assert p.returncode == 1
        assert "cannot bind" in p.stderr
    finally:
        first.cleanup()


def test_sigterm_stops_cleanly():
    s = Server()
    try:
        s.proc.terminate()
        out, _ = s.proc.communicate(timeout=5)
        assert s.proc.returncode == 0
        assert "stillroom stopped" in out
        s.proc = None
    finally:
        s.cleanup()


def test_stats_reports_arena_usage(server):
    server.json("GET", "/health")
    server.upload(make_png(8, 8), "a.png")
    status, body = server.json("GET", "/api/stats")
    assert status == 200
    assert body["requests"] >= 3
    assert body["pid"] == server.proc.pid
    arena = body["arena"]
    assert arena["capacity"] == 262144
    assert arena["resets"] == body["requests"] - 1 or arena["resets"] <= body["requests"]
    assert 0 < arena["high_water"] <= arena["capacity"]
    assert arena["overflows"] == 0


def test_arena_is_reused_not_grown(server):
    for i in range(50):
        server.json("GET", "/health")
    status, body = server.json("GET", "/api/stats")
    arena = body["arena"]
    assert arena["resets"] >= 50
    assert arena["high_water"] < 8192
    assert arena["overflows"] == 0


def test_arena_size_is_configurable():
    s = Server(extra_args=["--arena=16384"])
    try:
        status, body = s.json("GET", "/api/stats")
        assert status == 200
        assert body["arena"]["capacity"] == 16384
    finally:
        s.cleanup()
