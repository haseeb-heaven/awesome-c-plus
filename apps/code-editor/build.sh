#!/usr/bin/env bash
# Build code-editor (C+ GTK4 + GtkSourceView code editor).
#
# The GTK4 / GtkSourceView shim (src/gtk4_ui.c) is ordinary C compiled with
# pkg-config flags; the C+ application (src/main.cp + src/editor_core.hp) is
# compiled and linked by the C+ 0.4.0-alpha toolchain.
#
# Usage: apps/code-editor/build.sh [--release|--debug]
# Requires: c+ 0.4.0-alpha, clang, GTK 4.10+ and GtkSourceView 5
#           (macOS: brew install gtk4 gtksourceview;
#            Debian/Ubuntu: sudo apt install libgtk-4-dev libgtksourceview-5-dev)
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODE="--release"
for arg in "$@"; do
  case "$arg" in
    --release) MODE="--release" ;;
    --debug) MODE="--debug" ;;
    -h | --help)
      sed -n '2,12p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    *)
      echo "code-editor build: unknown option '$arg'" >&2
      exit 2
      ;;
  esac
done

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
  elif command -v c+ >/dev/null 2>&1; then
    CPLUS="c+"
  else
    echo "code-editor build: C+ compiler not found (install c+ 0.4.0-alpha or set CPLUS=/path/to/c+)" >&2
    exit 1
  fi
fi
CC="${CC:-clang}"
if ! command -v pkg-config >/dev/null 2>&1; then
  echo "code-editor build: pkg-config not found" >&2
  exit 1
fi
if ! pkg-config --exists gtk4 gtksourceview-5; then
  echo "code-editor build: GTK4 / GtkSourceView 5 development files not found" >&2
  echo "  macOS: brew install gtk4 gtksourceview" >&2
  echo "  Linux: sudo apt install libgtk-4-dev libgtksourceview-5-dev" >&2
  exit 1
fi

mkdir -p "$PROJECT_DIR/bin"
GTK_CFLAGS="$(pkg-config --cflags gtk4 gtksourceview-5)"
GTK_LIBS="$(pkg-config --libs gtk4 gtksourceview-5)"
# shellcheck disable=SC2086
"$CC" -c -O2 -Wall -Wextra $GTK_CFLAGS \
  "$PROJECT_DIR/src/gtk4_ui.c" -o "$PROJECT_DIR/bin/gtk4_ui.o"

# shellcheck disable=SC2086
"$CPLUS" "$PROJECT_DIR/src/main.cp" -I"$PROJECT_DIR/src" "$MODE" --no-werror --sanitize=none \
  -o "$PROJECT_DIR/bin/code-editor" -- "$PROJECT_DIR/bin/gtk4_ui.o" $GTK_LIBS

echo "built $PROJECT_DIR/bin/code-editor"

if [ "$MODE" = "--release" ]; then
  case "$(uname -s)-$(uname -m)" in
    Darwin-arm64)
      mkdir -p "$PROJECT_DIR/dist"
      cp "$PROJECT_DIR/bin/code-editor" "$PROJECT_DIR/dist/code-editor-macos-arm64"
      echo "copied dist/code-editor-macos-arm64"
      ;;
  esac
fi
