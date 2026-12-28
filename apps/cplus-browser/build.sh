#!/usr/bin/env bash
# Build cplus-browser (C+ port of Falco) — macOS / Linux.
#
# Streams land as src/<module>/*.cp directories.  This script discovers them,
# links each module only once its dependencies are present, and passes
# -D FC_HAVE_<MODULE> (plus -D FC_SELFTEST_<MODULE> when the module exposes
# fc_<module>_selftest) and -D FC_PIPELINE once the whole render pipeline is
# available.  The CLI therefore compiles as the Wave 0 stub before the
# modules exist and as the full Wave 1 renderer once they land.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$PROJECT_DIR"

CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
  if [ -x "$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+" ]; then
    CPLUS="$HOME/.capy/work/cplus-sdk-0.4.0/bin/c+"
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
    -h|--help)
      echo "usage: build.sh [--release|--debug]"
      exit 0
      ;;
  esac
done

SRC_DIR="$PROJECT_DIR/src"
MODULES=(base cli dom html css style layout paint fonts canvas png svg image net)

mod_deps() {
  case "$1" in
    html|css) echo "dom" ;;
    style) echo "dom css" ;;
    layout) echo "dom style" ;;
    paint) echo "dom style layout canvas fonts image" ;;
    png|svg) echo "canvas" ;;
    image) echo "canvas net" ;;
    *) echo "" ;;
  esac
}

# Resolve the linkable module subset: a module is enabled when its directory
# has .cp sources and every dependency is enabled.
ENABLED=" "
changed=1
while [ "$changed" = "1" ]; do
  changed=0
  for mod in "${MODULES[@]}"; do
    case "$ENABLED" in *" $mod "*) continue ;; esac
    shopt -s nullglob
    raw=("$SRC_DIR/$mod"/*.cp)
    shopt -u nullglob
    files=()
    for f in "${raw[@]}"; do
      if grep -Eq "^[[:space:]]*int[[:space:]]+main[[:space:]]*\(" "$f"; then
        continue
      fi
      files+=("$f")
    done
    [ "${#files[@]}" -gt 0 ] || continue
    ok=1
    for dep in $(mod_deps "$mod"); do
      case "$ENABLED" in *" $dep "*) ;; *) ok=0 ;; esac
    done
    if [ "$ok" = "1" ]; then
      ENABLED="$ENABLED$mod "
      changed=1
    fi
  done
done

has_module() {
  case "$ENABLED" in *" $1 "*) return 0 ;; esac
  return 1
}

SOURCES=("$SRC_DIR/main.cp")
DEFINES=()
SKIPPED=()
for mod in "${MODULES[@]}"; do
  if has_module "$mod"; then
    shopt -s nullglob
    raw=("$SRC_DIR/$mod"/*.cp)
    shopt -u nullglob
    files=()
    for f in "${raw[@]}"; do
      # stand-alone tools / harnesses carry their own main(); skip them
      if grep -Eq "^[[:space:]]*int[[:space:]]+main[[:space:]]*\(" "$f"; then
        continue
      fi
      files+=("$f")
    done
    SOURCES+=("${files[@]}")
    upper="$(echo "$mod" | tr '[:lower:]' '[:upper:]')"
    DEFINES+=("-D" "FC_HAVE_${upper}")
    if grep -rEq "fc_${mod}_selftest[[:space:]]*\(" "$SRC_DIR/$mod" --include='*.cp'; then
      DEFINES+=("-D" "FC_SELFTEST_${upper}")
    fi
  elif [ -d "$SRC_DIR/$mod" ]; then
    SKIPPED+=("$mod")
  fi
done
if [ "${#SKIPPED[@]}" -gt 0 ]; then
  echo "waiting on modules (dependencies not present): ${SKIPPED[*]}" >&2
fi

# The render pipeline needs HTML/DOM/CSS/style/layout/paint/canvas/PNG + net.
PIPELINE_OK=1
for need in dom html css style layout paint canvas png net fonts image; do
  if ! has_module "$need"; then
    PIPELINE_OK=0
  fi
done
if [ "$PIPELINE_OK" = "1" ]; then
  DEFINES+=("-D" "FC_PIPELINE")
fi

# STB image shim for the image module (compiled against the SDK's bundled stb).
SDK_DIR="$(cd "$(dirname "$CPLUS")/.." && pwd)"
EXTRA_INCLUDES=()
if has_module image && [ -f "$SRC_DIR/image/fc_stb_shim.c" ]; then
  SOURCES+=("$SRC_DIR/image/fc_stb_shim.c")
  [ -d "$SDK_DIR/third_party/stb" ] && EXTRA_INCLUDES+=("-I$SDK_DIR/third_party/stb")
fi

# Optional C shims (e.g. CoreText font lookup, SDL3) when present.
shopt -s nullglob
shims=("$PROJECT_DIR"/shims/*.c)
shopt -u nullglob
if [ "${#shims[@]}" -gt 0 ] && { has_module fonts || has_module window; }; then
  SOURCES+=("${shims[@]}")
fi

# System libraries for the modules that need them.
LDFLAGS=()
BREW_PREFIX="$(brew --prefix 2>/dev/null || true)"
if has_module net || has_module png; then
  if [ -n "$BREW_PREFIX" ]; then
    [ -d "$BREW_PREFIX/opt/openssl@3/lib" ] && LDFLAGS+=("-L$BREW_PREFIX/opt/openssl@3/lib")
    [ -d "$BREW_PREFIX/opt/openssl@3/include" ] && LDFLAGS+=("-I$BREW_PREFIX/opt/openssl@3/include")
    [ -d "$BREW_PREFIX/opt/brotli/lib" ] && LDFLAGS+=("-L$BREW_PREFIX/opt/brotli/lib")
    [ -d "$BREW_PREFIX/opt/brotli/include" ] && LDFLAGS+=("-I$BREW_PREFIX/opt/brotli/include")
    [ -d "$BREW_PREFIX/opt/zlib/lib" ] && LDFLAGS+=("-L$BREW_PREFIX/opt/zlib/lib")
    [ -d "$BREW_PREFIX/opt/zlib/include" ] && LDFLAGS+=("-I$BREW_PREFIX/opt/zlib/include")
  fi
  LDFLAGS+=("-lz")
fi
if has_module net; then
  LDFLAGS+=("-lssl" "-lcrypto" "-lbrotlidec" "-lbrotlicommon")
fi
if has_module fonts; then
  LDFLAGS+=("-lm")
  if [ "$(uname -s)" = "Darwin" ]; then
    LDFLAGS+=("-framework" "CoreText" "-framework" "CoreFoundation")
  fi
fi

mkdir -p "$PROJECT_DIR/bin"
"$CPLUS" "$MODE" --no-werror --sanitize=none -I "$PROJECT_DIR/src/include" \
  "${EXTRA_INCLUDES[@]}" "${DEFINES[@]}" "${LDFLAGS[@]}" "${SOURCES[@]}" -o "$PROJECT_DIR/bin/cplus-browser"
echo "built bin/cplus-browser"

if [ "$MODE" = "--release" ]; then
  OS="$(uname -s | tr '[:upper:]' '[:lower:]')"
  [ "$OS" = "darwin" ] && OS="macos"
  ARCH="$(uname -m)"
  case "$ARCH" in
    arm64|aarch64) ARCH="arm64" ;;
    x86_64|amd64) ARCH="x86_64" ;;
  esac
  mkdir -p "$PROJECT_DIR/dist"
  cp "$PROJECT_DIR/bin/cplus-browser" "$PROJECT_DIR/dist/cplus-browser-${OS}-${ARCH}"
  echo "copied dist/cplus-browser-${OS}-${ARCH}"
fi
echo "bin/cplus-browser"
