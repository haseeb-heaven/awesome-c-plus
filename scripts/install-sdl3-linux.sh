#!/usr/bin/env bash
# Ensure SDL3 development files are available on Linux CI runners.
# Tries the distribution package first, then builds SDL3 from source with the
# video backends disabled (the showcase builds and tests run headlessly).
set -euo pipefail

if pkg-config --exists sdl3 2>/dev/null; then
  echo "SDL3 ${SDL3_VERSION_OVERRIDE:-present}: $(pkg-config --modversion sdl3)"
  exit 0
fi

if command -v apt-get >/dev/null 2>&1; then
  sudo apt-get update -qq || true
  if sudo apt-get install -y libsdl3-dev >/dev/null 2>&1 && pkg-config --exists sdl3; then
    echo "SDL3 installed from apt: $(pkg-config --modversion sdl3)"
    exit 0
  fi
fi

VER="${SDL3_VERSION:-release-3.2.24}"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
git clone --quiet --depth 1 --branch "$VER" https://github.com/libsdl-org/SDL.git "$work/SDL"
cmake -S "$work/SDL" -B "$work/build" \
  -DCMAKE_BUILD_TYPE=Release \
  -DSDL_SHARED=ON -DSDL_STATIC=OFF \
  -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_TEST_LIBRARY=OFF \
  -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_KMSDRM=OFF -DSDL_OFFSCREEN=ON -DSDL_DUMMYVIDEO=ON
cmake --build "$work/build" --parallel "$(nproc)"
sudo cmake --install "$work/build" >/dev/null
sudo ldconfig
pkg-config --modversion sdl3
