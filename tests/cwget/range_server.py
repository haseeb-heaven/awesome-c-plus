#!/usr/bin/env python3
"""Local HTTP fixture server for the cwget test suite.

Endpoints (all on 127.0.0.1, port chosen by the OS unless --port is given):

  /file/<name>?size=N&seed=S      deterministic bytes, honours Range (206)
  /norange/<name>?size=N          deterministic bytes, ignores Range (always 200)
  /chunked/<name>?size=N          no Content-Length (Transfer-Encoding: chunked)
  /slow/<name>?size=N&rate=B      range-capable, throttled to B bytes/second
  /flaky/<key>?size=N&fails=2     first `fails` requests answer 503, then bytes
  /stall/<key>?size=N&cut=N&fail=1  first `fail` responses cut the body at N bytes
  /hang?ms=3000                   sleeps, then serves a small file (timeout tests)
  /status/<code>                  bare status response
  /redirect?to=<url-encoded-path>  302 to the given path
  /auth/<name>?size=N             HTTP Basic (alice:secret), else 401
  /echo                           JSON of the request headers
  /__log                          JSON list of served requests (method, path, range, status)
  /__stats                        JSON {"requests": ..., "max_concurrent": ...}
  /__reset                        clear the log and counters
  /__shutdown                     stop the server

The server prints "PORT <n>" on stdout once it is listening.
"""

import argparse
import base64
import hashlib
import json
import sys
import threading
import time
import urllib.parse
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

STATS_LOCK = threading.Lock()
STATE = {
    "requests": 0,
    "in_flight": 0,
    "max_concurrent": 0,
    "log": [],
    "flaky": {},
    "stall": {},
}

PAYLOAD_CACHE = {}
PAYLOAD_LOCK = threading.Lock()


def payload(size, seed=0):
    key = (size, seed)
    with PAYLOAD_LOCK:
        if key in PAYLOAD_CACHE:
            return PAYLOAD_CACHE[key]
    block = hashlib.sha256(f"cwget-payload-{seed}".encode()).digest()
    chunks = []
    produced = 0
    counter = 0
    while produced < size:
        piece = hashlib.sha256(block + counter.to_bytes(4, "big")).digest()
        chunks.append(piece)
        produced += len(piece)
        counter += 1
    data = b"".join(chunks)[:size]
    with PAYLOAD_LOCK:
        PAYLOAD_CACHE[key] = data
    return data


def query_int(qs, name, default):
    vals = qs.get(name)
    if not vals:
        return default
    try:
        return int(vals[0])
    except ValueError:
        return default


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):  # keep the test output clean
        pass

    # ---- helpers -------------------------------------------------------
    def _qs(self):
        parsed = urllib.parse.urlsplit(self.path)
        return parsed.path, urllib.parse.parse_qs(parsed.query)

    def _log(self, path, status, extra=None):
        record = {
            "method": self.command,
            "path": path,
            "range": self.headers.get("Range", ""),
            "status": status,
            "time": time.time(),
        }
        if extra:
            record.update(extra)
        with STATS_LOCK:
            STATE["log"].append(record)

    def _send_json(self, obj, status=200):
        body = json.dumps(obj).encode()
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _send_status(self, code):
        body = f"status {code}\n".encode()
        self.send_response(code)
        self.send_header("Content-Type", "text/plain")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def _parse_range(self, total):
        """Parse a single bytes range; returns (start, end) or None, or 'bad'."""
        hdr = self.headers.get("Range")
        if not hdr:
            return None
        if not hdr.startswith("bytes="):
            return "bad"
        spec = hdr[len("bytes="):].strip()
        if "," in spec:
            spec = spec.split(",")[0].strip()
        if "-" not in spec:
            return "bad"
        a, b = spec.split("-", 1)
        try:
            if a == "":
                n = int(b)
                if n <= 0:
                    return "bad"
                start = max(0, total - n)
                return (start, total - 1)
            start = int(a)
            end = int(b) if b != "" else total - 1
        except ValueError:
            return "bad"
        if start > end or start >= total or end < 0:
            return "bad"
        if end >= total:
            end = total - 1
        return (start, end)

    def _serve_bytes(self, data, allow_ranges=True, status_code=None, content_type="application/octet-stream"):
        total = len(data)
        path = self.path
        rng = self._parse_range(total) if allow_ranges else None
        if rng == "bad":
            self._log(path, 416)
            self.send_response(416)
            self.send_header("Content-Range", f"bytes */{total}")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if rng is None:
            self._log(path, 200)
            self.send_response(200)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(total))
            if allow_ranges:
                self.send_header("Accept-Ranges", "bytes")
            self.end_headers()
            self.wfile.write(data)
            return
        start, end = rng
        chunk = data[start:end + 1]
        self._log(path, 206, {"served": [start, end]})
        self.send_response(206)
        self.send_header("Content-Type", content_type)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Range", f"bytes {start}-{end}/{total}")
        self.send_header("Content-Length", str(len(chunk)))
        self.end_headers()
        self.wfile.write(chunk)

    # ---- dispatch ------------------------------------------------------
    def do_GET(self):
        path, qs = self._qs()
        with STATS_LOCK:
            STATE["requests"] += 1
            STATE["in_flight"] += 1
            if STATE["in_flight"] > STATE["max_concurrent"]:
                STATE["max_concurrent"] = STATE["in_flight"]
        try:
            self._dispatch(path, qs)
        except (BrokenPipeError, ConnectionResetError):
            pass
        finally:
            with STATS_LOCK:
                STATE["in_flight"] -= 1

    def do_HEAD(self):
        path, qs = self._qs()
        size = query_int(qs, "size", 1024)
        seed = query_int(qs, "seed", 0)
        data = payload(size, seed)
        self.send_response(200)
        self.send_header("Accept-Ranges", "bytes")
        self.send_header("Content-Length", str(len(data)))
        self.end_headers()

    def _dispatch(self, path, qs):
        if path == "/__log":
            with STATS_LOCK:
                log = list(STATE["log"])
            self._send_json(log)
            return
        if path == "/__stats":
            with STATS_LOCK:
                stats = {k: STATE[k] for k in ("requests", "in_flight", "max_concurrent")}
                stats["log"] = list(STATE["log"])
            self._send_json(stats)
            return
        if path == "/__reset":
            with STATS_LOCK:
                STATE["requests"] = 0
                STATE["in_flight"] = 0
                STATE["max_concurrent"] = 0
                STATE["log"] = []
                STATE["flaky"] = {}
                STATE["stall"] = {}
            self._send_json({"ok": True})
            return
        if path == "/__shutdown":
            self._send_json({"ok": True})
            threading.Thread(target=self.server.shutdown, daemon=True).start()
            return
        if path == "/echo":
            self._send_json({
                "user_agent": self.headers.get("User-Agent", ""),
                "x_custom": self.headers.get("X-Custom", ""),
                "authorization": self.headers.get("Authorization", ""),
                "path": path,
            })
            return
        if path.startswith("/hang"):
            ms = query_int(qs, "ms", 3000)
            time.sleep(ms / 1000.0)
            self._serve_bytes(payload(query_int(qs, "size", 128), 0), allow_ranges=True)
            return
        if path.startswith("/status/"):
            try:
                code = int(path.rsplit("/", 1)[1])
            except ValueError:
                code = 400
            self._log(path, code)
            self._send_status(code)
            return
        if path == "/redirect":
            target = qs.get("to", ["/file/redirected.bin?size=1024"])[0]
            self._log(path, 302)
            self.send_response(302)
            self.send_header("Location", target)
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if path.startswith("/auth/"):
            want = "Basic " + base64.b64encode(b"alice:secret").decode()
            if self.headers.get("Authorization", "") != want:
                self._log(path, 401)
                self.send_response(401)
                self.send_header("WWW-Authenticate", 'Basic realm="cwget"')
                self.send_header("Content-Length", "0")
                self.end_headers()
                return
            size = query_int(qs, "size", 2048)
            self._serve_bytes(payload(size, 7), allow_ranges=True)
            return
        if path.startswith("/file/"):
            size = query_int(qs, "size", 4096)
            seed = query_int(qs, "seed", 0)
            self._serve_bytes(payload(size, seed), allow_ranges=True)
            return
        if path.startswith("/norange/"):
            size = query_int(qs, "size", 4096)
            seed = query_int(qs, "seed", 0)
            self._serve_bytes(payload(size, seed), allow_ranges=False)
            return
        if path.startswith("/chunked/"):
            size = query_int(qs, "size", 4096)
            data = payload(size, query_int(qs, "seed", 0))
            self._log(path, 200, {"chunked": True})
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Transfer-Encoding", "chunked")
            self.end_headers()
            step = 4096
            for i in range(0, len(data), step):
                part = data[i:i + step]
                self.wfile.write(f"{len(part):x}\r\n".encode() + part + b"\r\n")
            self.wfile.write(b"0\r\n\r\n")
            return
        if path.startswith("/slow/"):
            size = query_int(qs, "size", 65536)
            rate = max(1, query_int(qs, "rate", 32768))
            data = payload(size, query_int(qs, "seed", 0))
            self._serve_slow(data, rate)
            return
        if path.startswith("/flaky/"):
            key = path[len("/flaky/"):]
            size = query_int(qs, "size", 2048)
            fails = query_int(qs, "fails", 2)
            code = query_int(qs, "code", 503)
            with STATS_LOCK:
                seen = STATE["flaky"].get(key, 0)
                STATE["flaky"][key] = seen + 1
            if seen < fails:
                self._log(path, code, {"flaky": True})
                self._send_status(code)
                return
            self._serve_bytes(payload(size, 3), allow_ranges=True)
            return
        if path.startswith("/stall/"):
            key = path[len("/stall/"):]
            size = query_int(qs, "size", 65536)
            cut = query_int(qs, "cut", 16384)
            fails = query_int(qs, "fail", 1)
            seed = query_int(qs, "seed", 0)
            data = payload(size, seed)
            with STATS_LOCK:
                seen = STATE["stall"].get(key, 0)
                STATE["stall"][key] = seen + 1
            if seen < fails:
                self._log(path, 200, {"stall": True})
                rng = self._parse_range(len(data))
                start, end = (0, len(data) - 1) if rng in (None, "bad") else rng
                region = data[start:end + 1]
                self.send_response(206 if rng not in (None, "bad") else 200)
                self.send_header("Accept-Ranges", "bytes")
                if rng not in (None, "bad"):
                    self.send_header("Content-Range", f"bytes {start}-{end}/{len(data)}")
                self.send_header("Content-Length", str(len(region)))
                self.end_headers()
                send = min(cut, len(region))
                self.wfile.write(region[:send])
                self.wfile.flush()
                self.close_connection = True
                return
            self._serve_bytes(data, allow_ranges=True)
            return
        self._log(path, 404)
        self._send_status(404)

    def _serve_slow(self, data, rate):
        total = len(data)
        path = self.path
        rng = self._parse_range(total)
        if rng == "bad":
            self._log(path, 416)
            self.send_response(416)
            self.send_header("Content-Range", f"bytes */{total}")
            self.send_header("Content-Length", "0")
            self.end_headers()
            return
        if rng is None:
            start, end = 0, total - 1
            code = 200
        else:
            start, end = rng
            code = 206
        region = data[start:end + 1]
        self._log(path, code, {"slow": True, "served": [start, end]})
        self.send_response(code)
        self.send_header("Content-Type", "application/octet-stream")
        self.send_header("Accept-Ranges", "bytes")
        if code == 206:
            self.send_header("Content-Range", f"bytes {start}-{end}/{total}")
        self.send_header("Content-Length", str(len(region)))
        self.end_headers()
        step = max(1024, rate // 20)
        sent = 0
        started = time.time()
        while sent < len(region):
            part = region[sent:sent + step]
            try:
                self.wfile.write(part)
                self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError):
                return
            sent += len(part)
            target = started + sent / rate
            delay = target - time.time()
            if delay > 0:
                time.sleep(min(delay, 0.5))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()
    server = ThreadingHTTPServer(("127.0.0.1", args.port), Handler)
    server.daemon_threads = True
    print(f"PORT {server.server_address[1]}", flush=True)
    try:
        server.serve_forever(poll_interval=0.1)
    except KeyboardInterrupt:
        pass
    finally:
        server.server_close()


if __name__ == "__main__":
    main()
