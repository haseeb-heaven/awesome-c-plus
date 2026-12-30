#!/usr/bin/env bash
# Build voxel-runner (SDL3 window + OpenGL 3.3 core, src/main.cp).
set -euo pipefail
DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS_BIN:-$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+}"
if [ ! -x "$CPLUS" ]; then CPLUS="$(command -v c+ || true)"; fi
if [ -z "$CPLUS" ]; then echo "error: C+ compiler not found (set CPLUS_BIN)" >&2; exit 1; fi
mkdir -p "$DIR/bin"
if pkg-config --exists sdl3 2>/dev/null; then
  SDL_CFLAGS="$(pkg-config --cflags sdl3)"
  SDL_LIBS="$(pkg-config --libs sdl3)"
elif [ -d /opt/homebrew/include/SDL3 ]; then
  SDL_CFLAGS="-I/opt/homebrew/include"
  SDL_LIBS="-L/opt/homebrew/lib -lSDL3 -Wl,-rpath,/opt/homebrew/lib"
else
  echo "error: SDL3 not found. Install SDL3 (macOS: brew install sdl3; Linux: apt-get install libsdl3-dev)." >&2
  exit 1
fi
GL_LIBS=""
case "$(uname -s)" in
  Darwin) GL_LIBS="-framework OpenGL" ;;
  Linux)  GL_LIBS="-lGL -ldl" ;;
esac
# shellcheck disable=SC2086
"$CPLUS" "$DIR/src/main.cp" --release --sanitize=none --no-werror $SDL_CFLAGS -o "$DIR/bin/voxel-runner" -- $SDL_LIBS $GL_LIBS -lm
case "$(uname -s)-$(uname -m)" in
  Darwin-arm64)
    mkdir -p "$DIR/dist"
    cp "$DIR/bin/voxel-runner" "$DIR/dist/voxel-runner-macos-arm64"
    ;;
esac
echo "built $DIR/bin/voxel-runner"
