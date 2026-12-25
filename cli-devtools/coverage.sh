#!/bin/sh
# Measure line coverage of the C+ CLI sources.
# Preprocess each tool with the C+ driver, compile the lowered unit with
# clang coverage instrumentation, run the end-to-end test suite, and map
# llvm-cov line counts back to the original .cp/.hp source lines.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
CPLUS=${CPLUS_BIN:-"$ROOT/build/c+"}
COV_DIR=${CLI_COV_DIR:-"$ROOT/build/cov"}
CC=${CLI_COV_CC:-clang}
ROCK=/opt/homebrew/opt/llvm/bin
COV="$ROCK/llvm-cov"
PROFDATA="$ROCK/llvm-profdata"
if [ ! -x "$COV" ]; then
    COV=$(command -v llvm-cov || true)
    PROFDATA=$(command -v llvm-profdata || true)
fi
if [ -z "$COV" ] || [ -z "$PROFDATA" ] || [ ! -x "$COV" ]; then
    echo "coverage.sh: llvm-cov/llvm-profdata not found" >&2
    exit 2
fi
mkdir -p "$COV_DIR/bin"
for tool in cgrep cfd cdu; do
    rm -f "$COV_DIR/$tool.profraw" "$COV_DIR/$tool".*.profraw "$COV_DIR/$tool.profdata"
    nice -n 10 "$CPLUS" "$ROOT/$tool/$tool.cp" -E -o "$COV_DIR/$tool.i"
    nice -n 10 "$CC" -O0 -g -fprofile-instr-generate -fcoverage-mapping \
        -c "$COV_DIR/$tool.i" -o "$COV_DIR/$tool.o"
    "$CC" -fprofile-instr-generate "$COV_DIR/$tool.o" \
        "$ROOT/build/libcplus_runtime.a" -lm -lpthread -o "$COV_DIR/$tool.cov"
    cat > "$COV_DIR/bin/$tool" <<WRAP
#!/bin/sh
LLVM_PROFILE_FILE="$COV_DIR/$tool.%p.profraw" exec "$COV_DIR/$tool.cov" "\$@"
WRAP
    chmod +x "$COV_DIR/bin/$tool"
done
if ! CLI_BIN_DIR="$COV_DIR/bin" sh "$ROOT/tests/run_cli_tests.sh"; then
    echo "coverage.sh: test suite failed; coverage is incomplete" >&2
    exit 1
fi
for tool in cgrep cfd cdu; do
    "$PROFDATA" merge -sparse "$COV_DIR/$tool".*.profraw -o "$COV_DIR/$tool.profdata"
done
python3 "$ROOT/tests/coverage_report.py" "$ROOT" "$COV_DIR" "$COV"
