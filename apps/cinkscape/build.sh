#!/usr/bin/env bash
# Build cinkscape (C+ vector editor + SVG rasteriser) with the SDL3 window.
#   macOS: brew install sdl3
#   Linux: apt-get install libsdl3-dev zlib1g-dev   (or the distro equivalent)
set -euo pipefail

HERE="$(cd "$(dirname "$0")" && pwd)"
SDK="${CPLUS_SDK_DIR:-$( [ -d "$HOME/.capy/work/cplus-sdk-0.4.0" ] && echo "$HOME/.capy/work/cplus-sdk-0.4.0" || echo "$HOME/.capy/work/cplus-sdk" )}"
if [ -x "$SDK/bin/c+" ]; then
  export PATH="$SDK/bin:$PATH"
fi
CPLUS="${CPLUS:-c+}"
if ! command -v "$CPLUS" >/dev/null 2>&1; then
  echo "error: C+ compiler not found (set CPLUS or run scripts/bootstrap-toolchain.sh)" >&2
  exit 1
fi

if pkg-config --exists sdl3 2>/dev/null; then
  SDL_CFLAGS="$(pkg-config --cflags sdl3)"
  SDL_LIBS="$(pkg-config --libs sdl3)"
elif [ -d /opt/homebrew/include/SDL3 ]; then
  SDL_CFLAGS="-I/opt/homebrew/include"
  SDL_LIBS="-L/opt/homebrew/lib -lSDL3 -Wl,-rpath,/opt/homebrew/lib"
elif [ -d /usr/include/SDL3 ]; then
  SDL_CFLAGS="-I/usr/include"
  SDL_LIBS="-lSDL3"
else
  echo "error: SDL3 development files not found (macOS: brew install sdl3, Linux: apt-get install libsdl3-dev)" >&2
  exit 1
fi

mkdir -p "$HERE/bin"

# shellcheck disable=SC2086
"$CPLUS" "$HERE/src/main.cp" --release --sanitize=none --no-werror \
  -I"$SDK" $SDL_CFLAGS -o "$HERE/bin/cinkscape" -- $SDL_LIBS -lz -lm

case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$HERE/dist"
    cp "$HERE/bin/cinkscape" "$HERE/dist/cinkscape-macos-arm64"
    ;;
esac

echo "built $HERE/bin/cinkscape"
