#!/usr/bin/env bash
# Fetch / regenerate the input corpora used by the C+ blood-benchmarks ports.
# All inputs are the exact files the original benchmarks use; sha256 is checked.
set -euo pipefail

DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$DIR"
mkdir -p data

BLOOD_BENCH_COMMIT=0e90979cd3e180ba52350dc0aea21c9154237f90
SIMDJSON_DATA=4197c425e857f0ec38e89822fdd0bd9ea21f4daf

check_sha() {
    local file=$1 want=$2 got
    got=$(shasum -a 256 "$file" | awk '{print $1}')
    if [ "$got" != "$want" ]; then
        echo "sha256 mismatch for $file: got $got want $want" >&2
        exit 1
    fi
}

if [ ! -f data/floats.txt ]; then
    echo "==> generating data/floats.txt (deterministic, from blood-benchmarks gen.py)"
    curl -fsSL "https://raw.githubusercontent.com/anomalyco/blood-benchmarks/${BLOOD_BENCH_COMMIT}/benches/float-url/data/gen.py" -o /tmp/bb_float_gen.py
    # gen.py writes floats.txt and urls.txt (urls.txt is unused by the C+ port)
    python3 /tmp/bb_float_gen.py "$DIR/data"
fi
check_sha data/floats.txt b5c7dcf6571ba47a91649d90f670a20d9b1465f9ef98c7b1f4e77acf17d54e6d

BASE="https://raw.githubusercontent.com/simdjson/simdjson-data/${SIMDJSON_DATA}/jsonexamples"
while read -r name sha; do
    if [ ! -f "data/$name" ]; then
        echo "==> fetching data/$name"
        curl -fsSL "$BASE/$name" -o "data/$name"
    fi
    check_sha "data/$name" "$sha"
done <<'EOF'
twitter.json 30721e496a8d73cfc50658923c34eb2c0fbe15ee6835005e43ee624d8dedf200
citm_catalog.json a73e7a883f6ea8de113dff59702975e60119b4b58d451d518a929f31c92e2059
canada.json f83b3b354030d5dd58740c68ac4fecef64cb730a0d12a90362a7f23077f50d78
gsoc-2018.json 72f1ef4898d88049da856c2ab8f4ec3e2c968ce209b2bbfd16cef842eb2e185f
EOF
echo "data ok"
