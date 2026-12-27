#!/usr/bin/env python3
"""Enforce the repository's GitHub Actions supply-chain policy.

Rules checked for every file under .github/workflows/:

  1. Every `uses:` reference is pinned to a full 40-character commit SHA.
  2. Every workflow declares a top-level `permissions:` block (least privilege).
  3. No step uses `continue-on-error: true` unless it is the single documented
     advisory README-vs-release consistency step (allowlisted below).

Exit code 0 when clean, 1 when a rule is broken. Stdlib only (no PyYAML).

Usage: scripts/check-workflow-policy.py [--json]
"""
from __future__ import annotations

import argparse
import json
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
WORKFLOWS = ROOT / ".github" / "workflows"

USES_RE = re.compile(r"^\s*(?:-\s+)?uses:\s*(\S+)")
SHA_RE = re.compile(r"@[0-9a-f]{40}$")
CONTINUE_RE = re.compile(r"^\s*continue-on-error:\s*true\s*$")

# Advisory steps allowed to tolerate failure. Keep this list minimal and
# named in the report; everything else must block.
ALLOWED_ADVISORY = {
    "Advisory — README vs published release",
}


def step_name_before(lines: list[str], index: int) -> str:
    for j in range(index, max(-1, index - 12), -1):
        m = re.match(r"^\s*(?:-\s+)?name:\s*(.+?)\s*$", lines[j])
        if m:
            return m.group(1).strip().strip("'\"")
    return ""


def check_file(path: Path) -> list[str]:
    issues: list[str] = []
    text = path.read_text()
    lines = text.splitlines()
    rel = path.relative_to(ROOT).as_posix()

    if not any(re.match(r"^permissions:", line) for line in lines):
        issues.append(f"{rel}: missing top-level permissions block")

    for i, line in enumerate(lines):
        stripped = line.lstrip()
        if stripped.startswith("#"):
            continue
        m = USES_RE.match(line)
        if m:
            ref = m.group(1).strip("'\"")
            if ref.startswith("./"):
                continue
            if not SHA_RE.search(ref):
                issues.append(f"{rel}:{i + 1}: mutable action reference '{ref}' (pin to a 40-char SHA)")
        if CONTINUE_RE.match(line):
            name = step_name_before(lines, i)
            if name not in ALLOWED_ADVISORY:
                issues.append(
                    f"{rel}:{i + 1}: continue-on-error: true on step '{name or 'unknown'}' "
                    "is not in the advisory allowlist"
                )
    return issues


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--json", action="store_true", help="print a JSON report")
    args = ap.parse_args()

    files = sorted(WORKFLOWS.glob("*.yml")) + sorted(WORKFLOWS.glob("*.yaml"))
    if not files:
        print("no workflow files found", file=sys.stderr)
        return 1

    all_issues: list[str] = []
    checked_refs = 0
    for path in files:
        all_issues.extend(check_file(path))
        for line in path.read_text().splitlines():
            if USES_RE.match(line) and not line.lstrip().startswith("#"):
                checked_refs += 1

    if args.json:
        print(
            json.dumps(
                {
                    "workflows": len(files),
                    "uses_references": checked_refs,
                    "issues": all_issues,
                },
                indent=2,
            )
        )
    else:
        for issue in all_issues:
            print(issue, file=sys.stderr)
        if all_issues:
            print(f"workflow policy: {len(all_issues)} issue(s) in {len(files)} workflow(s)", file=sys.stderr)
        else:
            print(
                f"workflow policy: OK ({len(files)} workflows, {checked_refs} SHA-pinned action references)"
            )
    return 1 if all_issues else 0


if __name__ == "__main__":
    sys.exit(main())
