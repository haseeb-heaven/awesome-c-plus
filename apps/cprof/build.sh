#!/usr/bin/env bash
# Build cprof — the sampling CPU profiler for C+ programs — with the C+ compiler.
# Works on macOS (arm64/x86_64) and Linux (x86_64/aarch64). The sampling agent
# is Mach-O/macOS only; on Linux only the profiler CLI is built.
set -euo pipefail
cd "$(dirname "$0")"
MODE="${1:---release}"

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

mkdir -p bin dist
OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
ARCH="$(uname -m)"
if [ "$OS" = "darwin" ]; then
  # The in-process sampling agent is compiled as a shared library and injected
  # into the target with DYLD_INSERT_LIBRARIES; it is placed next to the
  # cprof binary in bin/ and dist/.
  "$CPLUS" src/cprof_agent.cp --release --default --no-werror --sanitize=none \
    -o bin/libcprof_agent.dylib -- -dynamiclib
  echo "built bin/libcprof_agent.dylib"
  cp bin/libcprof_agent.dylib dist/libcprof_agent.dylib
fi

if [ "$MODE" = "--debug" ]; then
  "$CPLUS" src/cprof.cp --default --no-werror --sanitize=none -I src -o bin/cprof
else
  "$CPLUS" src/cprof.cp --release --default --no-werror --sanitize=none -I src -o bin/cprof
fi
echo "built bin/cprof"

if [ "$OS" = "darwin" ] && [ "$ARCH" = "arm64" ]; then
  TARGET="dist/cprof-macos-arm64"
elif [ "$OS" = "linux" ]; then
  TARGET="dist/cprof-linux-${ARCH}"
else
  TARGET="dist/cprof-${OS}-${ARCH}"
fi
cp bin/cprof "$TARGET"
chmod +x "$TARGET"
echo "copied $TARGET"
