#!/usr/bin/env bash
# Build macos-launcher (C+ fuzzy launcher with an SDL3 window/UI).
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="$HOME/.capy/work/cplus-sdk-0.4.0"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"

mkdir -p "$HERE/bin" "$HERE/obj"

if [ "$(uname -s)" != "Darwin" ]; then
  echo "skipped: macos-launcher is macOS-only (Cocoa + ApplicationServices)"
  exit 0
fi
clang -c -fobjc-arc -O2 -mmacosx-version-min="${MACOSX_DEPLOYMENT_TARGET:-13.0}" -Wall -Wextra \
  "$HERE/src/mac_shim.m" -o "$HERE/obj/mac_shim.o"
SHIM_LINK=("$HERE/obj/mac_shim.o" -framework Cocoa -framework ApplicationServices -framework Foundation)

"$CPLUS" "$HERE/src/launcher_core.cp" --release --sanitize=none --no-werror \
  -I"$SDK" -I/opt/homebrew/include -o "$HERE/bin/macos-launcher" -- \
  "${SHIM_LINK[@]}" -L/opt/homebrew/lib -Wl,-rpath,/opt/homebrew/lib -lSDL3 -Wno-unused-command-line-argument

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/macos-launcher" "$HERE/dist/macos-launcher-macos-arm64"
    ;;
esac

echo "built $HERE/bin/macos-launcher"
