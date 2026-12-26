#!/usr/bin/env bash
# Fails if any built release binary still links the UBSan runtime.
# Release builds pass --sanitize=none so the binary runs without Homebrew LLVM.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
fail=0
count=0

if [ "$(uname -s)" = "Darwin" ] && command -v otool >/dev/null 2>&1; then
  for dir in "$ROOT"/apps/* "$ROOT"/games/*; do
    for bin in "$dir"/bin/*; do
      [ -f "$bin" ] && [ -x "$bin" ] || continue
      count=$((count + 1))
      if otool -L "$bin" 2>/dev/null | grep -q 'libclang_rt.ubsan'; then
        echo "UBSan runtime linked: ${bin#$ROOT/}" >&2
        fail=1
      fi
    done
  done
  echo "checked $count binaries for UBSan linkage"
fi

exit "$fail"
