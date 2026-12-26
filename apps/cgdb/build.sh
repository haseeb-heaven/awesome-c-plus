#!/usr/bin/env bash
# Build cgdb with the C+ compiler (macOS / Linux).
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.4.0-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi

MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done

mkdir -p "$PROJECT_DIR/bin"

# Embed the LLDB bridge (src/lldb_bridge.py) into the binary as a C string so
# the release executable is standalone.
python3 - "$PROJECT_DIR/src/lldb_bridge.py" "$PROJECT_DIR/src/bridge_embed.h" <<'PY'
import sys

src, dst = sys.argv[1], sys.argv[2]
data = open(src, "rb").read().decode("utf-8")
out = [
    "/* Generated from lldb_bridge.py by build.sh — do not edit. */",
    "#ifndef CGDB_BRIDGE_EMBED_H",
    "#define CGDB_BRIDGE_EMBED_H",
    "static const char *CGDB_BRIDGE_PY =",
]
for i in range(0, len(data), 2000):
    chunk = data[i:i + 2000]
    esc = chunk.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n")
    out.append('    "' + esc + '"')
out.append(";")
out.append("#endif")
with open(dst, "w") as fh:
    fh.write("\n".join(out) + "\n")
PY

"$CPLUS" "$PROJECT_DIR/src/cgdb.cp" "$MODE" --default --no-werror --sanitize=none -o "$PROJECT_DIR/bin/cgdb"
echo "built bin/cgdb"

if [ "$MODE" = "--release" ]; then
  mkdir -p "$PROJECT_DIR/dist"
  cp "$PROJECT_DIR/bin/cgdb" "$PROJECT_DIR/dist/cgdb-macos-arm64"
  echo "copied dist/cgdb-macos-arm64"
fi

echo "bin/cgdb"
