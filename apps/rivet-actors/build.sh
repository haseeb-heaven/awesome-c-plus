#!/usr/bin/env bash
# Build rivet-actors with the C+ compiler (c+ v0.4.0-alpha).
set -euo pipefail
cd "$(dirname "$0")"
if ! command -v c+ >/dev/null 2>&1; then
  export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
fi
command -v c+ >/dev/null 2>&1 || { echo "error: c+ compiler not found (see README: toolchain)" >&2; exit 1; }
mkdir -p bin
c+ src/rivet_actors.cp --release --sanitize=none -o bin/rivet-actors
echo "built bin/rivet-actors"
