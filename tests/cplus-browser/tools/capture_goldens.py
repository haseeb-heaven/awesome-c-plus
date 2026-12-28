#!/usr/bin/env python3
"""Capture golden PNGs for the cplus-browser (Falco -> C+) port.

Serves tests/cplus-browser/fixtures/pages over a loopback HTTP server and
renders every *.html fixture with the upstream Falco binary (poxk/Falco,
v1.0.0).  Writes:

  fixtures/golden/<name>.png      rendered output of the upstream binary
  fixtures/golden/manifest.json   upstream pin, commands, sha256, dimensions

Offline: the only network traffic is 127.0.0.1 loopback.

Usage:
  python3 tests/cplus-browser/tools/capture_goldens.py \
      [--falco BIN] [--pages DIR] [--out DIR] [--width 800] [--height 600]
"""
import argparse
import hashlib
import http.server
import json
import os
import struct
import subprocess
import sys
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TEST_DIR = os.path.dirname(HERE)
FIX_DIR = os.path.join(TEST_DIR, "fixtures")
DEFAULT_PAGES = os.path.join(FIX_DIR, "pages")
DEFAULT_OUT = os.path.join(FIX_DIR, "golden")
DEFAULT_FALCO = os.path.expanduser("~/.capy/work/falco-upstream/target/release/falco")
UPSTREAM_REPO = "https://github.com/poxk/Falco"
UPSTREAM_TAG = "v1.0.0"


def sha256_file(path):
    h = hashlib.sha256()
    with open(path, "rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def png_size(path):
    with open(path, "rb") as fh:
        head = fh.read(24)
    if len(head) < 24 or head[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"not a PNG: {path}")
    w, h = struct.unpack(">II", head[16:24])
    return w, h


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, fmt, *args):
        pass


def start_server(directory):
    handler = lambda *a, **kw: QuietHandler(*a, directory=directory, **kw)
    srv = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
    thread = threading.Thread(target=srv.serve_forever, daemon=True)
    thread.start()
    return srv, srv.server_address[1]


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--falco", default=DEFAULT_FALCO, help="upstream Falco binary")
    ap.add_argument("--pages", default=DEFAULT_PAGES, help="fixture HTML directory")
    ap.add_argument("--out", default=DEFAULT_OUT, help="golden output directory")
    ap.add_argument("--width", type=int, default=800)
    ap.add_argument("--height", type=int, default=600)
    args = ap.parse_args()

    if not os.path.isfile(args.falco):
        sys.exit(f"error: upstream Falco binary not found: {args.falco} "
                 f"(build it with: cd ~/.capy/work/falco-upstream && cargo build --release)")
    if not os.path.isdir(args.pages):
        sys.exit(f"error: pages directory not found: {args.pages}")

    os.makedirs(args.out, exist_ok=True)
    pages = sorted(f for f in os.listdir(args.pages) if f.endswith(".html"))
    if not pages:
        sys.exit("error: no .html fixtures found")

    try:
        version = subprocess.run([args.falco, "--version"], capture_output=True,
                                 text=True, check=True).stdout.strip()
    except Exception as exc:  # noqa: BLE001
        sys.exit(f"error: cannot run {args.falco} --version: {exc}")

    upstream_commit = ""
    git_dir = os.path.dirname(os.path.dirname(os.path.abspath(args.falco)))
    try:
        upstream_commit = subprocess.run(
            ["git", "-C", os.path.join(os.path.expanduser("~/.capy/work/falco-upstream")),
             "rev-parse", "HEAD"], capture_output=True, text=True, check=True).stdout.strip()
    except Exception:  # noqa: BLE001
        upstream_commit = "unknown"

    srv, port = start_server(args.pages)
    base_url = f"http://127.0.0.1:{port}"
    entries = []
    try:
        for name in pages:
            out_png = os.path.join(args.out, name[:-5] + ".png")
            url = f"{base_url}/{name}"
            cmd = [args.falco, url, "--out", out_png,
                   "--width", str(args.width), "--height", str(args.height)]
            t0 = time.perf_counter()
            proc = subprocess.run(cmd, capture_output=True, text=True)
            elapsed_ms = (time.perf_counter() - t0) * 1000.0
            if proc.returncode != 0 or not os.path.isfile(out_png):
                sys.exit(f"error: falco failed on {name}: rc={proc.returncode}\n{proc.stderr}")
            w, h = png_size(out_png)
            entries.append({
                "page": name,
                "url": f"/{name}",
                "golden": os.path.basename(out_png),
                "width": w,
                "height": h,
                "bytes": os.path.getsize(out_png),
                "sha256": sha256_file(out_png),
                "elapsed_ms": round(elapsed_ms, 1),
                "command": [os.path.basename(args.falco), url, "--out", out_png,
                            "--width", str(args.width), "--height", str(args.height)],
            })
            print(f"{name:<28} {w}x{h}  {os.path.getsize(out_png):>7} bytes  {elapsed_ms:7.1f} ms")
    finally:
        srv.shutdown()
        srv.server_close()

    manifest = {
        "upstream": {
            "repo": UPSTREAM_REPO,
            "tag": UPSTREAM_TAG,
            "commit": upstream_commit,
            "version": version,
            "binary_sha256": sha256_file(args.falco),
            "binary_bytes": os.path.getsize(args.falco),
            "binary_patch": "legacy-html-parser",
            "binary_patch_note": "upstream f0b4028 routes non-SVG pages through html::spec, which drops <body> and renders blank; tools/upstream-legacy-parser.patch restores the legacy parser the README documents",
        },
        "viewport": {"width": args.width, "height": args.height},
        "captured_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
        "fixtures": entries,
    }
    manifest_path = os.path.join(args.out, "manifest.json")
    with open(manifest_path, "w") as fh:
        json.dump(manifest, fh, indent=2)
        fh.write("\n")
    print(f"\nwrote {len(entries)} goldens + {manifest_path}")
    print(f"upstream: {version} commit {upstream_commit[:12]}")


if __name__ == "__main__":
    main()
