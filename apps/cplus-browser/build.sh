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
MODULES=(base cli dom html css style layout paint fonts canvas png svg image net js bindings forms subres window)

mod_deps() {
  case "$1" in
    html|css) echo "dom" ;;
    style) echo "dom css" ;;
    layout) echo "dom style" ;;
    paint) echo "dom style layout canvas fonts image" ;;
    png|svg) echo "canvas" ;;
    image) echo "canvas net" ;;
    js) echo "base" ;;
    bindings) echo "dom html js net" ;;
    forms) echo "dom html" ;;
    subres) echo "dom css image net fonts" ;;
    window) echo "dom html css style layout paint canvas fonts net png js bindings subres forms" ;;
    *) echo "" ;;
  esac
}

# SDL3 drives the interactive window module.  Locate it via pkg-config or the
# usual Homebrew / /usr/local prefixes; without SDL3 the window module is
# simply left out (the `open` command falls back to its exit-4 message).
SDL3_CFLAGS=()
SDL3_LIBS=()
HAVE_SDL3=0
if [ -d "$SRC_DIR/window" ]; then
  if command -v pkg-config >/dev/null 2>&1 && pkg-config --exists sdl3 2>/dev/null; then
    HAVE_SDL3=1
    for tok in $(pkg-config --cflags sdl3); do SDL3_CFLAGS+=("$tok"); done
    for tok in $(pkg-config --libs sdl3); do SDL3_LIBS+=("$tok"); done
  elif [ -f "/opt/homebrew/include/SDL3/SDL.h" ]; then
    HAVE_SDL3=1
    SDL3_CFLAGS+=("-I/opt/homebrew/include")
    SDL3_LIBS+=("-L/opt/homebrew/lib" "-lSDL3" "-Wl,-rpath,/opt/homebrew/lib")
  elif [ -f "/usr/local/include/SDL3/SDL.h" ]; then
    HAVE_SDL3=1
    SDL3_CFLAGS+=("-I/usr/local/include")
    SDL3_LIBS+=("-L/usr/local/lib" "-lSDL3" "-Wl,-rpath,/usr/local/lib")
  fi
fi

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
    if [ "$mod" = "window" ] && [ "$HAVE_SDL3" != "1" ]; then
      continue
    fi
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
if [ -d "$SRC_DIR/window" ] && ! has_module window && [ "$HAVE_SDL3" != "1" ]; then
  echo "note: window module disabled (SDL3 not found; install sdl3 with 'brew install sdl3')" >&2
fi

# The render pipeline needs HTML/DOM/CSS/style/layout/paint/canvas/PNG + net.
PIPELINE_OK=1
for need in dom html css style layout paint canvas png net fonts image subres; do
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

# Optional concurrent prefetch shim (libcurl).  When present the CLI fetches
# page subresources in parallel into the response cache; otherwise it falls
# back to the serial fetch path.
PREFETCH_SHIM="$PROJECT_DIR/shims/fc_prefetch_shim.c"
HAVE_PREFETCH=0
if [ -f "$PREFETCH_SHIM" ] && printf '#include <curl/curl.h>\n' | cc -E - >/dev/null 2>&1; then
  if printf '#include <curl/curl.h>\nint main(void){return 0;}\n' > /tmp/fc_curl_probe.c 2>/dev/null && \
     cc /tmp/fc_curl_probe.c -lcurl -o /tmp/fc_curl_probe >/dev/null 2>&1; then
    HAVE_PREFETCH=1
    SOURCES+=("$PREFETCH_SHIM")
    DEFINES+=("-D" "FC_HAVE_PREFETCH")
    rm -f /tmp/fc_curl_probe.c /tmp/fc_curl_probe
  fi
fi

# Optional C shims (e.g. CoreText font lookup, SDL3) when present.
# The SDL3 shim is compiled only when the window module is enabled.
shopt -s nullglob
shims=("$PROJECT_DIR"/shims/*.c)
shopt -u nullglob
for s in "${shims[@]}"; do
  case "$(basename "$s")" in
    fc_prefetch_shim.c)
      continue
      ;;
    fc_window_sdl.c)
      if has_module window; then
        # The SDL3 window shim is plain C: compile it with the host compiler
        # like the other platform shims and link the object.  This keeps the
        # C+ allocator instrumentation rewrite away from SDL3's opaque structs
        # and keeps C shim analysis independent of the C+ translation units.
        SDL_SHIM_OBJ="$PROJECT_DIR/bin/objs/fc_window_sdl.o"
        mkdir -p "$PROJECT_DIR/bin/objs"
        CC="${CC:-cc}"
        OPT_FLAG="-O2"
        [ "$MODE" = "--debug" ] && OPT_FLAG="-O0"
        "$CC" "$OPT_FLAG" -c "$s" ${SDL3_CFLAGS[@]+"${SDL3_CFLAGS[@]}"} -o "$SDL_SHIM_OBJ"
        SOURCES+=("$SDL_SHIM_OBJ")
      fi
      ;;
    *)
      if has_module fonts || has_module window; then
        SOURCES+=("$s")
      fi
      ;;
  esac
done

# System libraries for the modules that need them.
LDFLAGS=()
if [ "$HAVE_PREFETCH" = "1" ]; then
  LDFLAGS+=("-lcurl")
fi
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
if has_module window && [ "$HAVE_SDL3" = "1" ]; then
  LDFLAGS+=("${SDL3_LIBS[@]}")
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
