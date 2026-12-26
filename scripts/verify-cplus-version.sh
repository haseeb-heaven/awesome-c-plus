#!/usr/bin/env bash
# Verify the installed C+ compiler matches the version pinned in
# scripts/bootstrap-toolchain.sh (CPLUS_VERSION default).
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
pin="$(sed -n 's/^CPLUS_VERSION="\${CPLUS_VERSION:-\([^"}]*\)}"/\1/p' "$ROOT/scripts/bootstrap-toolchain.sh" | head -1)"
if [ -z "$pin" ]; then
  echo "error: cannot read CPLUS_VERSION pin from scripts/bootstrap-toolchain.sh" >&2
  exit 1
fi
want="${pin#v}"
got="$(c+ --version 2>&1 | head -n 1 || true)"
case "$got" in
  *"$want"*) echo "c+ version OK: $got (pin $pin)" ;;
  *)
    echo "error: c+ version mismatch: expected pin $pin, got '$got'" >&2
    exit 1
    ;;
esac
