#!/usr/bin/env bash
# Build the C+ media proof apps: image, text, audio and video bridges.
set -euo pipefail
PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "error: C+ compiler not found. Install c+ 0.3.3-alpha or set CPLUS=/path/to/c+" >&2
    exit 1
  fi
fi
SDK="${CPLUS_SDK_DIR:-$(cd "$(dirname "$CPLUS")/.." && pwd)}"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
  esac
done
CC="${CC:-clang}"
FRAMEWORKS=""
if [ "$(uname -s)" = "Darwin" ]; then
  FRAMEWORKS="-framework CoreAudio -framework AudioToolbox -framework CoreFoundation"
fi
have_pkg() { command -v pkg-config >/dev/null 2>&1 && pkg-config --exists "$1"; }
build_obj() { # name source cflags...
  local name=$1 src=$2; shift 2
  [ -f "$PROJECT_DIR/build/$name" ] && return 0
  "$CC" -c "$src" -o "$PROJECT_DIR/build/$name" -O2 "$@"
}
mkdir -p "$PROJECT_DIR/bin" "$PROJECT_DIR/build"
last=""
build_stb() {
  build_obj stb_impl.o "$SDK/third_party/stb/stb_impl.c" -I"$SDK/third_party/stb"
}
build_miniaudio() {
  build_obj miniaudio.o "$SDK/third_party/miniaudio/miniaudio_impl.c" \
    -I"$SDK/third_party/miniaudio"
}
build_stb
build_miniaudio
"$CPLUS" "$PROJECT_DIR/src/image_proof.cp" "$MODE" --default --no-werror --sanitize=none \
  -I"$SDK/third_party/stb" -o "$PROJECT_DIR/bin/image_proof" -- "$PROJECT_DIR/build/stb_impl.o"
last=bin/image_proof
"$CPLUS" "$PROJECT_DIR/src/text_proof.cp" "$MODE" --default --no-werror --sanitize=none \
  -I"$SDK/third_party/stb" -o "$PROJECT_DIR/bin/text_proof" -- "$PROJECT_DIR/build/stb_impl.o"
last=bin/text_proof
# shellcheck disable=SC2046
"$CPLUS" "$PROJECT_DIR/src/audio_proof.cp" "$MODE" --default --no-werror --sanitize=none \
  -I"$SDK/third_party/miniaudio" -o "$PROJECT_DIR/bin/audio_proof" -- \
  "$PROJECT_DIR/build/miniaudio.o" $FRAMEWORKS -Wno-unused-command-line-argument
last=bin/audio_proof
if have_pkg libavformat; then
  # shellcheck disable=SC2046
  if ! "$CPLUS" "$PROJECT_DIR/src/video_proof.cp" "$MODE" --default --no-werror --sanitize=none \
      $(pkg-config --cflags libavformat libavcodec libavutil) \
      -o "$PROJECT_DIR/bin/video_proof" -- \
      $(pkg-config --libs libavformat libavcodec libavutil) \
      -Wno-unused-command-line-argument 2>"$PROJECT_DIR/build/video_proof.build.log"; then
    # shellcheck disable=SC2046
    "$CPLUS" "$PROJECT_DIR/src/video_proof.cp" "$MODE" --legacy-c --no-werror --sanitize=none \
      $(pkg-config --cflags libavformat libavcodec libavutil) \
      -o "$PROJECT_DIR/bin/video_proof" -- \
      $(pkg-config --libs libavformat libavcodec libavutil) \
      -Wno-unused-command-line-argument
  fi
  last=bin/video_proof
else
  echo "warning: FFmpeg development files missing; skipping video_proof" >&2
fi
echo "$last"
