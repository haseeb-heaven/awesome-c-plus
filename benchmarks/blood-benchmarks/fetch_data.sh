#!/usr/bin/env bash
# Fetch / regenerate the input corpora used by the C+ blood-benchmarks ports.
# All inputs are the exact files the original benchmarks use; sha256 (or the
# known total byte size for Silesia) is checked.
set -euo pipefail

DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
cd "$DIR"
mkdir -p data

BLOOD_BENCH_COMMIT=0e90979cd3e180ba52350dc0aea21c9154237f90
SIMDJSON_DATA=4197c425e857f0ec38e89822fdd0bd9ea21f4daf
REBAR_COMMIT=463d00f31887e84c38467805b9e3122c314b9521

check_sha() {
    local file=$1 want=$2 got
    got=$(shasum -a 256 "$file" | awk '{print $1}')
    if [ "$got" != "$want" ]; then
        echo "sha256 mismatch for $file: got $got want $want" >&2
        exit 1
    fi
}

fetch_sha() {
    local file=$1 url=$2 want=$3
    if [ ! -f "$file" ]; then
        echo "==> fetching $file"
        mkdir -p "$(dirname "$file")"
        curl -fsSL "$url" -o "$file"
    fi
    check_sha "$file" "$want"
}

# ---- float-url: deterministic floats.txt -----------------------------------
if [ ! -f data/floats.txt ]; then
    echo "==> generating data/floats.txt (deterministic, from blood-benchmarks gen.py)"
    curl -fsSL "https://raw.githubusercontent.com/anomalyco/blood-benchmarks/${BLOOD_BENCH_COMMIT}/benches/float-url/data/gen.py" -o /tmp/bb_float_gen.py
    python3 /tmp/bb_float_gen.py "$DIR/data"
fi
check_sha data/floats.txt b5c7dcf6571ba47a91649d90f670a20d9b1465f9ef98c7b1f4e77acf17d54e6d

# ---- json: simdjson corpora ------------------------------------------------
JJSON="https://raw.githubusercontent.com/simdjson/simdjson-data/${SIMDJSON_DATA}/jsonexamples"
fetch_sha data/twitter.json "$JJSON/twitter.json" 30721e496a8d73cfc50658923c34eb2c0fbe15ee6835005e43ee624d8dedf200
fetch_sha data/citm_catalog.json "$JJSON/citm_catalog.json" a73e7a883f6ea8de113dff59702975e60119b4b58d451d518a929f31c92e2059
fetch_sha data/canada.json "$JJSON/canada.json" f83b3b354030d5dd58740c68ac4fecef64cb730a0d12a90362a7f23077f50d78
fetch_sha data/gsoc-2018.json "$JJSON/gsoc-2018.json" 72f1ef4898d88049da856c2ab8f4ec3e2c968ce209b2bbfd16cef842eb2e185f

# ---- Silesia-12 corpus (211,938,580 B), from the public SilesiaCorpus mirror
SILESIA=data/silesia
if [ ! -f "$SILESIA/xml" ]; then
    echo "==> fetching Silesia-12 into $SILESIA"
    mkdir -p "$SILESIA"
    for n in dickens mozilla mr nci ooffice osdb reymont samba sao webster x-ray xml; do
        if [ ! -f "$SILESIA/$n" ]; then
            curl -fsSL "https://raw.githubusercontent.com/MiloszKrajewski/SilesiaCorpus/master/$n.zip" -o "/tmp/$n.zip"
            unzip -qo "/tmp/$n.zip" -d "$SILESIA"
            rm -f "/tmp/$n.zip"
        fi
    done
fi
TOTAL=$(cat "$SILESIA"/dickens "$SILESIA"/mozilla "$SILESIA"/mr "$SILESIA"/nci "$SILESIA"/ooffice \
      "$SILESIA"/osdb "$SILESIA"/reymont "$SILESIA"/samba "$SILESIA"/sao "$SILESIA"/webster \
      "$SILESIA"/x-ray "$SILESIA"/xml | wc -c | tr -d ' ')
if [ "$TOTAL" != "211938580" ]; then
    echo "Silesia-12 size mismatch: got $TOTAL want 211938580" >&2
    exit 1
fi

# ---- markdown: pinned public Markdown corpora ------------------------------
MD=data/markdown
mkdir -p "$MD/raw"
MDLIST=$(cat <<'EOF'
rust_1.85.0_RELEASES.md https://raw.githubusercontent.com/rust-lang/rust/1.85.0/RELEASES.md 7d6a1892e6ecf23f5cb5056f57e6db0ba0be95915843f69d663e403a80fa4c61
node_v22.14.0_CHANGELOG_V22.md https://raw.githubusercontent.com/nodejs/node/v22.14.0/doc/changelogs/CHANGELOG_V22.md b287c0c8e7712e8e8ce4d41b387540ff01bc8ab55d0651b91fa9c3d3825e90b4
node_v22.14.0_CHANGELOG_V20.md https://raw.githubusercontent.com/nodejs/node/v22.14.0/doc/changelogs/CHANGELOG_V20.md 92f66acde6895fbdbbaf6ddf4debe54c27334bbe7dab09d60b022959d388cce2
cargo_0.86.0_CHANGELOG.md https://raw.githubusercontent.com/rust-lang/cargo/0.86.0/CHANGELOG.md f66cd9d4b25fc9635f545e2ca0961bc3d190df0c95b2c8766792794da3c6021d
node_v22.14.0_fs.md https://raw.githubusercontent.com/nodejs/node/v22.14.0/doc/api/fs.md e3d3f53503aa16aa72bfee4f9e14a43cdec61b9b7a4a2d303624dbec7761adea
ruff_0.9.7_CHANGELOG.md https://raw.githubusercontent.com/astral-sh/ruff/0.9.7/CHANGELOG.md b6cf48856623a419610f5a96a74a4735acc7338abb867251a13e01849c181d54
gfm_spec_0.29.0.gfm.14.txt https://raw.githubusercontent.com/github/cmark-gfm/0.29.0.gfm.14/test/spec.txt 7d8e5814befec287ac116786d81ff14e0adc9b13295b4494649e995408fd871c
cm_spec_0.31.2.txt https://raw.githubusercontent.com/commonmark/commonmark-spec/0.31.2/spec.txt 257c41ad946f7a1414a499aca402a1aa8fdac3678532266611348c1cf54f4b80
node_v22.14.0_crypto.md https://raw.githubusercontent.com/nodejs/node/v22.14.0/doc/api/crypto.md ccd599b27df99c7a52add5515e66c5a971cbbd74fa27f29adca48cd9a6324b2e
node_v22.14.0_stream.md https://raw.githubusercontent.com/nodejs/node/v22.14.0/doc/api/stream.md edfd61d554e94406479701f101f84a93fb1f9d2c1698a78332b32954642d3952
ripgrep_14.1.1_CHANGELOG.md https://raw.githubusercontent.com/BurntSushi/ripgrep/14.1.1/CHANGELOG.md d60f8cf2583aa295378437ca8856246991107a2c24aec62e329ef6a016bb84f4
ripgrep_14.1.1_GUIDE.md https://raw.githubusercontent.com/BurntSushi/ripgrep/14.1.1/GUIDE.md 9dd96f163700ab5b41296cef3555b535c80c19e2ea25c7925c21b133d96d9537
md4c_v0.6.0_README.md https://raw.githubusercontent.com/mity/md4c/v0.6.0/README.md d41d56bff54ca8aa9b3fd6635fd305a1b82a82d8089cfb468c3b0800331347f6
pulldown_0.13.6_README.md https://raw.githubusercontent.com/pulldown-cmark/pulldown-cmark/v0.13.6/README.md 83c86a8d5c92c4d033667da29bc16288cdf6ba855cb8368f296bd35d49eb163d
rust_1.85.0_README.md https://raw.githubusercontent.com/rust-lang/rust/1.85.0/README.md 0f0d7a250d44e4f69929d45a1128d7ec341a4291ffc0c0a9686344cc46d8dedf
EOF
)
while read -r n u sha; do
    [ -n "$n" ] || continue
    fetch_sha "$MD/raw/$n" "$u" "$sha"
done <<< "$MDLIST"
if [ ! -f "$MD/real_docs.md" ]; then
    python3 - "$MD/raw" "$MD" <<'PY'
import pathlib, sys
raw, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
cm = (raw / "cm_spec_0.31.2.txt").read_bytes()
(out / "cm_spec_20x.md").write_bytes(b"\n".join([cm] * 20))
gfm = (raw / "gfm_spec_0.29.0.gfm.14.txt").read_bytes()
(out / "gfm_spec_16x.md").write_bytes(b"\n".join([gfm] * 16))
names = ["rust_1.85.0_RELEASES.md","node_v22.14.0_CHANGELOG_V22.md","node_v22.14.0_CHANGELOG_V20.md",
         "cargo_0.86.0_CHANGELOG.md","node_v22.14.0_fs.md","ruff_0.9.7_CHANGELOG.md",
         "gfm_spec_0.29.0.gfm.14.txt","cm_spec_0.31.2.txt","node_v22.14.0_crypto.md",
         "node_v22.14.0_stream.md","ripgrep_14.1.1_CHANGELOG.md","ripgrep_14.1.1_GUIDE.md",
         "md4c_v0.6.0_README.md","pulldown_0.13.6_README.md","rust_1.85.0_README.md"]
parts = []
for n in names:
    b = (raw / n).read_bytes()
    if not b.endswith(b"\n"):
        b += b"\n"
    parts.append(b)
(out / "real_docs.md").write_bytes(b"\n".join(parts))
PY
fi

# ---- yaml corpora (generated) ----------------------------------------------
if [ ! -f data/yaml/flow.yaml ]; then
    python3 src/gen_yaml_corpus.py data/yaml
fi

# ---- regex haystacks -------------------------------------------------------
RH="https://raw.githubusercontent.com/BurntSushi/rebar/${REBAR_COMMIT}/benchmarks/haystacks"
fetch_sha data/regex/en-sampled.txt "$RH/opensubtitles/en-sampled.txt" 0d40805f6d02c8fe02bd75945b98911891f707e8ecb939e018446858065d76ea
fetch_sha data/regex/rust-src-tools.txt "$RH/rust-src-tools-3b0d4813.txt" 7d43cc8dfd053b083b809bd7ce7d4a074f2fd24a6b7ec38908b3966f3324fa36

echo "data ok"
