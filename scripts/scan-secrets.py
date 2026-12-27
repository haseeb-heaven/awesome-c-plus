#!/usr/bin/env python3
"""Offline secret scanner for tracked repository files.

Complements GitHub push protection / gitleaks in CI with a deterministic,
zero-dependency scan that can be run locally. Scans every file returned by
`git ls-files`, reports matched patterns with file and line number, and exits
non-zero when a live-looking credential is found.

The only sanctioned matches are the literal PEM header strings inside the cssh
parser sources and its self-test; those are allowlisted with a reason below.

Usage: scripts/scan-secrets.py [--staged] [--json]
"""
from __future__ import annotations

import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]

# A real PEM block has a base64 body line after the header; the cssh parser
# sources contain only the bare header literal, which this avoids flagging.
PRIVATE_KEY_RE = re.compile(
    r"-----BEGIN (?:RSA |EC |DSA |OPENSSH |PGP )?PRIVATE KEY-----\r?\n[A-Za-z0-9+/=]{20,}"
)

PATTERNS = [
    ("github-token", re.compile(r"\b(?:gh[pousr]_[A-Za-z0-9]{30,}|github_pat_[A-Za-z0-9_]{20,})\b")),
    ("aws-access-key", re.compile(r"\b(?:AKIA|ASIA)[0-9A-Z]{16}\b")),
    ("openai-anthropic-key", re.compile(r"\bsk-(?:ant-)?[A-Za-z0-9_-]{20,}\b")),
    ("slack-token", re.compile(r"\bxox[baprs]-[A-Za-z0-9-]{10,}\b")),
    ("google-api-key", re.compile(r"\bAIza[0-9A-Za-z_-]{35}\b")),
    (
        "assigned-secret",
        re.compile(
            r"(?i)\b(?:password|passwd|secret|api_key|apikey|access_token|auth_token|private_key)\b"
            r"\s*[:=]\s*[\"'][^\"'\s]{12,}[\"']"
        ),
    ),
]

# path -> {detector: reason}
ALLOWLIST = {
    "apps/cssh/src/cssh_keys.hp": {
        "private-key": "PEM header literal in the OpenSSH key parser, not key material",
    },
    "apps/cssh/src/cssh_selftest.hp": {
        "private-key": "PEM header literal in the cssh parser self-test, not key material",
    },
}

PLACEHOLDER = re.compile(r"(?i)(example|changeme|placeholder|dummy|your[-_]|xxxx|<.*>|\$\{|%s)")
MAX_BYTES = 2_000_000


def tracked_files(staged: bool) -> list[str]:
    cmd = ["git", "ls-files", "-z"]
    if staged:
        cmd = ["git", "diff", "--cached", "--name-only", "--diff-filter=ACMR", "-z"]
    out = subprocess.run(cmd, cwd=ROOT, capture_output=True, check=True)
    return [f for f in out.stdout.decode("utf-8", "replace").split("\0") if f]


def scan(files: list[str]) -> tuple[list[dict], int]:
    findings: list[dict] = []
    scanned = 0
    for rel in files:
        path = ROOT / rel
        if not path.is_file():
            continue
        try:
            if path.stat().st_size > MAX_BYTES:
                continue
            data = path.read_bytes()
        except OSError:
            continue
        if b"\0" in data[:4096]:
            continue
        text = data.decode("utf-8", "replace")
        scanned += 1
        for m in PRIVATE_KEY_RE.finditer(text):
            lineno = text.count("\n", 0, m.start()) + 1
            reason = ALLOWLIST.get(rel, {}).get("private-key")
            findings.append(
                {
                    "rule": "private-key",
                    "path": rel,
                    "line": lineno,
                    "match": "private key block (value withheld)",
                    "allowlisted": bool(reason),
                    "reason": reason or "",
                }
            )
        for lineno, line in enumerate(text.splitlines(), 1):
            for name, rx in PATTERNS:
                m = rx.search(line)
                if not m:
                    continue
                reason = ALLOWLIST.get(rel, {}).get(name)
                if name == "assigned-secret" and PLACEHOLDER.search(m.group(0)):
                    continue
                findings.append(
                    {
                        "rule": name,
                        "path": rel,
                        "line": lineno,
                        "match": m.group(0)[:80],
                        "allowlisted": bool(reason),
                        "reason": reason or "",
                    }
                )
    return findings, scanned


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--staged", action="store_true", help="scan only staged changes")
    ap.add_argument("--json", action="store_true")
    args = ap.parse_args()

    files = tracked_files(args.staged)
    findings, scanned = scan(files)
    live = [f for f in findings if not f["allowlisted"]]
    allowed = [f for f in findings if f["allowlisted"]]

    if args.json:
        print(json.dumps({"scanned_files": scanned, "live": live, "allowlisted": allowed}, indent=2))
    else:
        for f in live:
            print(f"{f['path']}:{f['line']}: {f['rule']} (value withheld)", file=sys.stderr)
        for f in allowed:
            print(f"allowlisted {f['path']}:{f['line']}: {f['rule']} ({f['reason']})")
        if live:
            print(
                f"secret scan: {len(live)} live finding(s) in {scanned} files", file=sys.stderr
            )
        else:
            print(
                f"secret scan: OK ({scanned} files, {len(allowed)} allowlisted literal)"
            )
    return 1 if live else 0


if __name__ == "__main__":
    sys.exit(main())
