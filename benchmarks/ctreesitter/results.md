# ctreesitter benchmarks

Measured on this Apple Silicon MacBook Pro (arm64, Darwin), C+ v0.3.3-alpha
`--release` binary (`apps/ctreesitter/bin/ctreesitter`), with
`python3 benchmarks/ctreesitter/bench.py`. The machine was shared with other
builds while measuring, so numbers vary by roughly ±15% between runs.

## Method

`bench.py` generates two deterministic corpora in a temporary directory:

- **JSON**: 6,000 records shaped
  `{"id":…,"name":"record-N","score":…,"active":true|false,"tags":["alpha","beta","gamma"],"meta":{"owner":"user-N","depth":[N,N+1,N+2]}}`
  — 872,242 bytes, 438,004 CST nodes.
- **C**: 1,200 generated functions (parameter lists, a `for` loop, an
  `if`/`else`, a `printf` call, a `return`) plus a `struct` declaration —
  205,340 bytes, 404,427 CST nodes.

It then runs `ctreesitter bench FILE -g G -n 40 --incremental 400 --json`,
which:

1. parses the file 40 times in-process, timing the whole `ct_parse_full`
   call (lazy lexer + parser + node array);
2. starts from the parsed tree and applies 400 single-byte edits inside
   identifier / number / string tokens (chosen deterministically), timing
   `ct_tree_edit` (candidate search + fragment reparse + splice) for each,
   and verifying every 25th edit against a fresh parse.

The CPython baseline loads the same JSON file with `json.loads` 20 times
in-process (after a warm-up call) and takes the mean.

## Results

| Corpus | Bytes | Nodes | Full parse (ms) | Throughput | Incremental edit (µs) | Nodes reused | Full fallbacks |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| JSON | 872,242 | 438,004 | 53.463 | 15.6 MB/s | 1,398.5 | 100.0% | 0 |
| C | 205,340 | 404,427 | 77.755 | 2.5 MB/s | 593.2 | 100.0% | 0 |

- **Incremental vs full parse**: incremental edits are **38x faster** than a
  full JSON parse and **131x faster** than a full C parse. All 400 edits per
  corpus spliced a fresh fragment without falling back to a full parse, and
  every verified edit matched a fresh parse node-for-node.
- **Edit locality**: a single edit touches 1–2 leaf tokens; `--stats` shows
  `reparsed_bytes` of 1–12 bytes and node reuse above 99.9% on these corpora.
  The µs figure is dominated by copying the node array during the splice
  (O(total nodes)), not by re-parsing.
- **vs CPython `json.loads`**: CPython parses the same JSON corpus in
  **12.778 ms**; ctreesitter's full parse + CST is **4.18x slower**
  (53.463 ms). That comparison is not apples-to-apples — CPython builds Python
  objects and no syntax tree, while ctreesitter builds a 438k-node CST with
  byte ranges, fields and comment nodes — but it is the closest available
  baseline and is reported honestly.
- **C throughput** is lower in MB/s because the C CST has about twice as many
  nodes per byte (long unary/binary expression wrap chains such as
  `multiplicative → unary → postfix → primary → number`) and the lexer walks
  seven regex tokens plus 66 literal buckets per token position.

## Reproduce

```sh
cd apps/ctreesitter && ./build.sh --release
cd ../..
python3 benchmarks/ctreesitter/bench.py            # full run (~20 s)
python3 benchmarks/ctreesitter/bench.py --quick    # smaller corpora (~5 s)
python3 benchmarks/ctreesitter/bench.py --json     # machine-readable
```

Raw sample output from the recorded run:

```text
ctreesitter benchmark on Darwin arm64
JSON corpus: 6000 records (872,242 bytes); C corpus: 1200 functions (205,340 bytes)

| Corpus | Bytes | Nodes | Full parse ms | MB/s | Incremental µs/edit | Nodes reused | Full fallbacks |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| JSON | 872,242 | 438,004 | 53.463 | 15.6 | 1398.5 | 100.0% | 0 |
| C | 205,340 | 404,427 | 77.755 | 2.5 | 593.2 | 100.0% | 0 |

CPython json.loads on the JSON corpus: 12.778 ms; ctreesitter full parse+CST is 4.18x slower
(it builds a 438,004-node concrete syntax tree; CPython builds Python objects without a tree).
Incremental edits are 38x faster than a full JSON parse and 131x faster than a full C parse.
```
