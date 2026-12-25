#!/bin/sh
# cedit test suite: core unit tests + headless GUI proof run + HTML checks.
#   sh app/cedit/tests/run_tests.sh
# Environment:
#   CPLUS      path to the C+ compiler (default build/c+)
#   SDL_VIDEODRIVER is forced to "dummy" for the proof run.
set -u

HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
APP=$(CDPATH= cd -- "$HERE/../../apps-desktop/cedit" && pwd)
ROOT=$(CDPATH= cd -- "$APP/../.." && pwd)
CPLUS="${CPLUS:-}"
if [ -z "$CPLUS" ]; then
    if [ -x "$HOME/.capy/work/cplus-sdk/bin/c+" ]; then
        CPLUS="$HOME/.capy/work/cplus-sdk/bin/c+"
    elif command -v c+ >/dev/null 2>&1; then
        CPLUS="c+"
    fi
fi
TMP=$(mktemp -d "${TMPDIR:-/tmp}/cedit_test.XXXXXX")
PASS=0
FAIL=0

cleanup() {
    rm -rf "$TMP"
}
trap cleanup EXIT INT TERM

ok() {
    PASS=$((PASS + 1))
    printf 'PASS %s\n' "$1"
}

bad() {
    FAIL=$((FAIL + 1))
    printf 'FAIL %s\n' "$1"
}

require_file() { # path label
    if [ -s "$1" ]; then ok "$2"; else bad "$2 (missing or empty: $1)"; fi
}

require_grep() { # pattern file label
    if grep -Fq -- "$1" "$2" 2>/dev/null; then ok "$3"; else bad "$3 (pattern '$1' not in $2)"; fi
}

reject_grep() { # pattern file label
    if grep -Fq -- "$1" "$2" 2>/dev/null; then bad "$3 (unexpected '$1' in $2)"; else ok "$3"; fi
}

if [ ! -x "$CPLUS" ]; then
    echo "cedit tests: C+ compiler not found at $CPLUS" >&2
    echo "  build it first: cmake --build build --target c+ --parallel 2" >&2
    exit 2
fi

# --- 1. core unit tests (no SDL) -------------------------------------------
echo "== cedit core tests =="
if nice -n 10 "$CPLUS" "$HERE/test_core.cp" --default --no-werror --sanitize=none \
        -I"$ROOT" -o "$TMP/test_core" >"$TMP/test_core.build.log" 2>&1; then
    if "$TMP/test_core" >"$TMP/test_core.out" 2>&1; then
        tail -1 "$TMP/test_core.out"
        ok "core test binary exits 0"
    else
        cat "$TMP/test_core.out"
        bad "core tests reported failures"
    fi
    require_grep "CEDIT_CORE_TESTS passed=" "$TMP/test_core.out" "core test summary printed"
    if grep -Eq 'failed=0$' "$TMP/test_core.out"; then
        ok "core tests failed=0"
    else
        bad "core tests failed count not zero"
    fi
else
    tail -20 "$TMP/test_core.build.log"
    bad "core test binary failed to build"
fi

# --- 2. GUI binary build ---------------------------------------------------
echo "== cedit app build =="
if ! pkg-config --exists sdl3 2>/dev/null; then
    echo "SKIP cedit GUI tests (SDL3 development files missing)"
else
    if nice -n 10 "$CPLUS" "$APP/src/cedit.cp" --release --default --no-werror --sanitize=none \
            -I"$ROOT" $(pkg-config --cflags sdl3) -o "$TMP/cedit" -- \
            $(pkg-config --libs sdl3) -Wno-unused-command-line-argument \
            >"$TMP/cedit.build.log" 2>&1; then
        ok "cedit builds with c+"
    else
        tail -30 "$TMP/cedit.build.log"
        bad "cedit build failed"
        echo "CEDIT_TESTS passed=$PASS failed=$FAIL"
        exit 1
    fi

    # --- 3. scripted proof run ---------------------------------------------
    echo "== cedit proof run =="
    FIXTURE="$HERE/fixtures/demo.md"
    if SDL_VIDEODRIVER=dummy "$TMP/cedit" --proof --fixture "$FIXTURE" \
            --html "$TMP/out.html" --shot-split "$TMP/split.bmp" \
            --shot-preview "$TMP/preview.bmp" --shot-lower "$TMP/lower.bmp" \
            --out-md "$TMP/edited.md" >"$TMP/proof.txt" 2>"$TMP/proof.err"; then
        ok "proof run exits 0"
    else
        cat "$TMP/proof.txt" "$TMP/proof.err"
        bad "proof run failed"
    fi
    cat "$TMP/proof.txt"
    require_grep "CEDIT_PROOF ok=1 " "$TMP/proof.txt" "proof line ok=1"
    require_grep "replaced=2 case_sensitive=1 typed=1 split_toggle=1 theme_toggle=1" \
        "$TMP/proof.txt" "proof scripted edit, find/replace and toggles"
    require_grep "html_checks=14 shots=3" "$TMP/proof.txt" "proof export and screenshot checks"

    # --- 4. exported HTML ---------------------------------------------------
    echo "== cedit HTML export =="
    require_file "$TMP/out.html" "HTML export written"
    require_grep "<!DOCTYPE html>" "$TMP/out.html" "HTML doctype"
    require_grep "<h2>Proof Edit</h2>" "$TMP/out.html" "typed heading exported"
    require_grep "<h1>Cedit Demo</h1>" "$TMP/out.html" "fixture heading exported"
    require_grep "<strong>bold</strong>" "$TMP/out.html" "strong rendered"
    require_grep "<em>italic</em>" "$TMP/out.html" "italic rendered"
    require_grep "<del>strike</del>" "$TMP/out.html" "strikethrough rendered"
    require_grep "<a href=\"https://example.com\">link</a>" "$TMP/out.html" "link rendered"
    require_grep "<pre><code class=\"language-c\">" "$TMP/out.html" "code fence language"
    require_grep "<pre><code class=\"language-python\">" "$TMP/out.html" "second code fence"
    require_grep "<li class=\"task\"><input type=\"checkbox\" checked disabled> Done task</li>" \
        "$TMP/out.html" "task list rendered"
    require_grep "<div class=\"alert alert-note\">" "$TMP/out.html" "alert rendered"
    require_grep "<th style=\"text-align:center\">Status</th>" "$TMP/out.html" "table alignment"
    require_grep "<hr>" "$TMP/out.html" "horizontal rule"
    require_grep "omega and omega" "$TMP/out.html" "match-case replace applied"
    require_grep "Alpha stays capitalised" "$TMP/out.html" "match-case preserved capitalised word"
    reject_grep "alpha and alpha" "$TMP/out.html" "old lowercase word replaced"
    require_grep "## Proof Edit" "$TMP/edited.md" "scripted edit written to markdown"

    # --- 5. screenshots -----------------------------------------------------
    echo "== cedit screenshots =="
    for shot in split preview lower; do
        if [ -s "$TMP/$shot.bmp" ] && [ "$(dd if="$TMP/$shot.bmp" bs=1 count=2 2>/dev/null)" = "BM" ]; then
            ok "$shot screenshot is a BMP"
        else
            bad "$shot screenshot missing or not BMP"
        fi
        if [ "$(wc -c <"$TMP/$shot.bmp" 2>/dev/null || echo 0)" -gt 100000 ]; then
            ok "$shot screenshot has real pixel data"
        else
            bad "$shot screenshot too small"
        fi
    done

    # --- 6. headless export with untrusted text ---------------------------
    echo "== cedit headless export =="
    {
        printf '# Nasty\n\n'
        printf '<script>alert("xss")</script> & **bold**\n\n'
        printf 'Broken markdown: ``` unterminated | a | b |\n'
        printf '\377\376 invalid utf8\n'
    } >"$TMP/nasty.md"
    if "$TMP/cedit" --export "$TMP/nasty.md" "$TMP/nasty.html" >"$TMP/export.txt" 2>&1; then
        ok "headless export exits 0"
    else
        cat "$TMP/export.txt"
        bad "headless export failed"
    fi
    require_grep "CEDIT_EXPORT ok=1" "$TMP/export.txt" "export proof line"
    require_grep "&lt;script&gt;alert(&quot;xss&quot;)&lt;/script&gt;" "$TMP/nasty.html" \
        "untrusted markup escaped"
    reject_grep "<script>alert" "$TMP/nasty.html" "no raw script tag in export"

    # --- 7. the proof is not a rubber stamp -------------------------------
    printf '' >"$TMP/empty.md"
    if SDL_VIDEODRIVER=dummy "$TMP/cedit" --proof --fixture "$TMP/empty.md" \
            --html "$TMP/empty.html" --shot-split "$TMP/e1.bmp" \
            --shot-preview "$TMP/e2.bmp" >"$TMP/empty_proof.txt" 2>&1; then
        bad "proof with empty fixture should fail"
    else
        ok "proof fails on empty fixture (checks are real)"
    fi
    require_grep "CEDIT_PROOF ok=0 " "$TMP/empty_proof.txt" "failed proof reports ok=0"
fi

echo "CEDIT_TESTS passed=$PASS failed=$FAIL"
[ "$FAIL" -eq 0 ]
