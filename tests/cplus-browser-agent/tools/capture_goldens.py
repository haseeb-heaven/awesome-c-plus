#!/usr/bin/env python3
"""Capture golden outputs for cplus-browser-agent from the upstream
blood-browser v0.1.1 release binary.

The tool serves tests/cplus-browser-agent/fixtures over a loopback HTTP
server (127.0.0.1, ephemeral port, zero external network), runs the pinned
upstream binary against every fixture page, and writes:

    tests/cplus-browser-agent/fixtures/golden/<page>/
        dom.html      from `html`
        text.txt      from `text`
        links.json    from `links`
        meta.json     from `metadata`
        md.md         from `markdown`
        tables.csv    from `tables --format csv`
        extract.json  from `extract --spec <fixtures/extract-spec.json>`
        shot.png      from `screenshot --viewport 640x500`
    tests/cplus-browser-agent/fixtures/golden/manifest.json

The manifest pins the upstream repository, release tag and commit, the
binary sha256, the release asset sha256, and the exact command line used for
every artefact (with sha256 of each output file).

Usage:
    python3 tests/cplus-browser-agent/tools/capture_goldens.py
        [--upstream-bin PATH] [--only PAGE] [--quiet]

Upstream binary lookup order: --upstream-bin, $BLOOD_BROWSER_BIN,
~/.capy/work/blood-browser-bin/blood-browser-macos-arm64,
~/.capy/work/blood-browser-upstream/target/release/blood-browser,
then `blood-browser` on PATH.
"""
from __future__ import annotations

import argparse
import hashlib
import functools
import http.server
import json
import os
import shutil
import subprocess
import sys
import threading
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
TESTS_DIR = HERE.parent
FIXTURES = TESTS_DIR / "fixtures"
PAGES_DIR = FIXTURES / "pages"
GOLDEN_DIR = FIXTURES / "golden"
SPEC_FILE = FIXTURES / "extract-spec.json"

UPSTREAM_REPO = "https://github.com/context-dot-dev/blood-browser"
UPSTREAM_TAG = "v0.1.1"
# The plan (docs/plans/blood-browser-port.md) pinned commit 7930f96, but the
# published v0.1.1 tag points at e10f752. Both are recorded so the manifest is
# truthful about what produced the goldens.
PLAN_PINNED_COMMIT = "7930f96"
UPSTREAM_TAG_COMMIT = "e10f75252b1e7b4317a4c102a86fdd6ffe5cbeb2"
RELEASE_ASSET = "blood-browser-macos-arm64.gz"
RELEASE_ASSET_SHA256 = "2d508b1d5e221196461ce174948debb32d02461e9aff038a359c37355ff5b34b"
UPSTREAM_BINARY_VERSION = "blood-browser 0.1.1"

VIEWPORT = "640x500"
COMMON_FLAGS = ["--no-javascript", "--clock-ms", "0", "--seed", "cplus-browser-agent"]


def binary_candidates(cli_value: str | None) -> list[Path]:
    out: list[Path] = []
    if cli_value:
        out.append(Path(cli_value).expanduser())
    env_value = os.environ.get("BLOOD_BROWSER_BIN")
    if env_value:
        out.append(Path(env_value).expanduser())
    out.append(Path.home() / ".capy/work/blood-browser-bin/blood-browser-macos-arm64")
    out.append(Path.home() / ".capy/work/blood-browser-upstream/target/release/blood-browser")
    on_path = shutil.which("blood-browser")
    if on_path:
        out.append(Path(on_path))
    return out


def find_binary(cli_value: str | None) -> Path:
    for cand in binary_candidates(cli_value):
        if cand.is_file() and os.access(cand, os.X_OK):
            return cand
    raise SystemExit(
        "error: upstream blood-browser v0.1.1 binary not found.\n"
        "Install it into ~/.capy/work/blood-browser-bin/ or pass --upstream-bin PATH."
    )


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as fh:
        for chunk in iter(lambda: fh.read(65536), b""):
            h.update(chunk)
    return h.hexdigest()


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, fmt: str, *args) -> None:  # noqa: A002 - stdlib signature
        pass

    def end_headers(self) -> None:
        self.send_header("Cache-Control", "no-store")
        super().end_headers()


FIXED_PORT = 17443


class LoopbackServer:
    """HTTP server on 127.0.0.1.

    A fixed port keeps absolute URLs in the goldens deterministic. If that
    port is busy an ephemeral port is used instead (the caller is told, and
    the goldens would then differ in the port number only).
    """

    def __init__(self, directory: Path, preferred_port: int = FIXED_PORT):
        handler = functools.partial(QuietHandler, directory=str(directory))
        self.ephemeral = False
        try:
            self.httpd = http.server.ThreadingHTTPServer(
                ("127.0.0.1", preferred_port), handler
            )
        except OSError:
            self.ephemeral = True
            self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), handler)
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)

    @property
    def base_url(self) -> str:
        host, port = self.httpd.server_address[:2]
        return f"http://{host}:{port}"

    def __enter__(self) -> "LoopbackServer":
        self.thread.start()
        return self

    def __exit__(self, *exc) -> None:
        self.httpd.shutdown()
        self.httpd.server_close()
        self.thread.join(timeout=5)


def page_names() -> list[str]:
    return sorted(p.name for p in PAGES_DIR.glob("*.html"))


def run_upstream(binary: Path, args: list[str], timeout: float) -> bytes:
    proc = subprocess.run(
        [str(binary), *args],
        capture_output=True,
        timeout=timeout,
        env={**os.environ, "NO_COLOR": "1"},
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"upstream failed ({proc.returncode}): {' '.join(args)}\n"
            f"stdout: {proc.stdout[:400]!r}\nstderr: {proc.stderr[:400]!r}"
        )
    return proc.stdout


def capture_page(
    binary: Path,
    base_url: str,
    page: str,
    out_dir: Path,
    timeout: float,
) -> list[dict]:
    url = f"{base_url}/pages/{page}"
    spec_path = SPEC_FILE
    commands: list[tuple[str, list[str], str]] = [
        ("dom.html", ["html", *COMMON_FLAGS, url], "html"),
        ("text.txt", ["text", *COMMON_FLAGS, url], "text"),
        ("links.json", ["links", *COMMON_FLAGS, url], "links"),
        ("meta.json", ["metadata", *COMMON_FLAGS, url], "metadata"),
        ("md.md", ["markdown", *COMMON_FLAGS, url], "markdown"),
        ("tables.csv", ["tables", "--format", "csv", *COMMON_FLAGS, url], "tables"),
        (
            "extract.json",
            ["extract", "--spec", spec_path.read_text(encoding="utf-8"), *COMMON_FLAGS, url],
            "extract",
        ),
    ]
    records: list[dict] = []
    for filename, args, label in commands:
        data = run_upstream(binary, args, timeout)
        target = out_dir / filename
        target.write_bytes(data)
        records.append(
            {
                "command": label,
                "file": filename,
                "sha256": sha256_bytes(data),
                "bytes": len(data),
                "argv": [a if a != spec_path.read_text(encoding="utf-8") else "<spec.json>" for a in args],
            }
        )

    shot_file = out_dir / "shot.png"
    shot_args = [
        "screenshot",
        "--viewport",
        VIEWPORT,
        *COMMON_FLAGS,
        url,
        "-o",
        str(shot_file),
    ]
    proc = subprocess.run(
        [str(binary), *shot_args],
        capture_output=True,
        timeout=timeout,
        env={**os.environ, "NO_COLOR": "1"},
    )
    if proc.returncode != 0:
        raise RuntimeError(
            f"upstream screenshot failed ({proc.returncode}) for {url}\n"
            f"stderr: {proc.stderr[:400]!r}"
        )
    shot = shot_file.read_bytes()
    os.chmod(shot_file, 0o644)
    if not shot.startswith(b"\x89PNG\r\n\x1a\n"):
        raise RuntimeError(f"screenshot for {page} is not a PNG")
    records.append(
        {
            "command": "screenshot",
            "file": "shot.png",
            "sha256": sha256_bytes(shot),
            "bytes": len(shot),
            "viewport": VIEWPORT,
            "argv": [str(shot_file) if a == str(shot_file) else a for a in shot_args],
        }
    )
    return records


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("--upstream-bin", default=None, help="path to blood-browser v0.1.1 binary")
    ap.add_argument("--only", default=None, help="capture only one fixture page (file name)")
    ap.add_argument("--timeout", type=float, default=60.0, help="per-command timeout seconds")
    ap.add_argument("--quiet", action="store_true")
    args = ap.parse_args()

    binary = find_binary(args.upstream_bin)
    version_out = subprocess.run(
        [str(binary), "version"], capture_output=True, text=True, timeout=args.timeout
    )
    binary_version = version_out.stdout.strip()
    if binary_version != UPSTREAM_BINARY_VERSION:
        print(
            f"warning: upstream binary reports {binary_version!r}, "
            f"expected {UPSTREAM_BINARY_VERSION!r}",
            file=sys.stderr,
        )

    pages = page_names()
    if args.only:
        pages = [p for p in pages if p == args.only or p.startswith(args.only)]
        if not pages:
            raise SystemExit(f"error: no fixture page matches {args.only!r}")

    GOLDEN_DIR.mkdir(parents=True, exist_ok=True)
    manifest_path = GOLDEN_DIR / "manifest.json"
    manifest: dict = {}
    if manifest_path.exists() and args.only:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    manifest.setdefault("pages", {})

    manifest.update(
        {
            "tool": "tests/cplus-browser-agent/tools/capture_goldens.py",
            "generated_by": "cplus-browser-agent Wave 0",
            "captured_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()),
            "upstream": {
                "repo": UPSTREAM_REPO,
                "release_tag": UPSTREAM_TAG,
                "release_tag_commit": UPSTREAM_TAG_COMMIT,
                "plan_pinned_commit": PLAN_PINNED_COMMIT,
                "note": (
                    "docs/plans/blood-browser-port.md pins 7930f96; the published "
                    "v0.1.1 GitHub tag resolves to e10f752. Goldens were captured "
                    "with the v0.1.1 release binary blood-browser-macos-arm64."
                ),
                "release_asset": RELEASE_ASSET,
                "release_asset_sha256": RELEASE_ASSET_SHA256,
                "binary_version": binary_version,
                "binary_sha256": sha256_file(binary),
            },
            "capture": {
                "viewport": VIEWPORT,
                "common_flags": COMMON_FLAGS,
                "extract_spec": json.loads(SPEC_FILE.read_text(encoding="utf-8")),
                "server": f"loopback 127.0.0.1:{FIXED_PORT} (no external network)",
                "os": f"{os.uname().sysname} {os.uname().machine}",
            },
        }
    )

    with LoopbackServer(FIXTURES) as server:
        if server.ephemeral:
            print(
                f"warning: loopback port {FIXED_PORT} busy; using {server.base_url} "
                "(absolute URLs in goldens will contain this port)",
                file=sys.stderr,
            )
        for page in pages:
            out_dir = GOLDEN_DIR / page.rsplit(".", 1)[0]
            out_dir.mkdir(parents=True, exist_ok=True)
            records = capture_page(binary, server.base_url, page, out_dir, args.timeout)
            manifest["pages"][page.rsplit(".", 1)[0]] = {
                "source": f"fixtures/pages/{page}",
                "source_sha256": sha256_file(PAGES_DIR / page),
                "outputs": records,
            }
            if not args.quiet:
                print(f"captured {page}: {len(records)} outputs -> {out_dir.relative_to(TESTS_DIR)}")

    manifest["pages"] = dict(sorted(manifest["pages"].items()))
    manifest_path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    if not args.quiet:
        print(f"wrote {manifest_path.relative_to(TESTS_DIR)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
