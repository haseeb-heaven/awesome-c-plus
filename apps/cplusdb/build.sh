#!/usr/bin/env bash
# Build cplusdb with the C+ compiler (c+ v0.3.3-alpha).
set -euo pipefail
cd "$(dirname "$0")"
if ! command -v c+ >/dev/null 2>&1; then
  export PATH="$HOME/.capy/work/cplus-sdk/bin:$PATH"
fi
command -v c+ >/dev/null 2>&1 || { echo "error: c+ compiler not found (see README: toolchain)" >&2; exit 1; }
mkdir -p bin
c+ build src/cplusdb.cp --release --sanitize=none -o bin/cplusdb
mkdir -p dist
if [ "$(uname -s)" = "Darwin" ] && [ "$(uname -m)" = "arm64" ]; then
  cp bin/cplusdb dist/cplusdb-macos-arm64
fi
echo "built bin/cplusdb"
