#!/usr/bin/env bash
# Verify SHA-256 checksums for release archives.
#
# Usage:
#   scripts/verify-checksums.sh <SHA256SUMS-file> [base-dir]
#
# Runs sha256sum/shasum -c against the checksum file from base-dir (default:
# current directory). Exits non-zero if any file is missing or mismatched.
set -euo pipefail

SUMS="${1:?usage: verify-checksums.sh <SHA256SUMS-file> [base-dir]}"
BASE="${2:-.}"
[ -f "$SUMS" ] || { echo "error: checksum file not found: $SUMS" >&2; exit 1; }
[ -d "$BASE" ] || { echo "error: base directory not found: $BASE" >&2; exit 1; }

SUMS_ABS="$(cd "$(dirname "$SUMS")" && pwd)/$(basename "$SUMS")"

if command -v sha256sum >/dev/null 2>&1; then
  CHECK=(sha256sum -c)
elif command -v shasum >/dev/null 2>&1; then
  CHECK=(shasum -a 256 -c)
else
  echo "error: neither sha256sum nor shasum found" >&2
  exit 1
fi

expected=$(grep -cve '^[[:space:]]*$' "$SUMS_ABS")
echo "verifying ${expected} entries from $(basename "$SUMS_ABS") in ${BASE} ..."
(cd "$BASE" && "${CHECK[@]}" "$SUMS_ABS")
echo "checksums OK (${expected} entries)"
