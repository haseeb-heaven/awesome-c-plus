# cbison — benchmark results

Run with `python3 benchmarks/cbison/bench.py --runs 5` on this Apple Silicon MacBook Pro
(macOS arm64), C+ 0.3.3-alpha, against **GNU Bison 2.3** (the system `/usr/bin/bison`) and
CPython 3.15 `json.loads`.

## Workload A — grammar to LALR(1) tables (189 rules, 64 nonterminals)

A generated grammar: a 60-level expression tower with `+ - * / AND OR` and unary minus
plus four statement rules (the grammar is deliberately conflict-heavy at the lower
levels; precedence resolves 76 shift/reduce conflicts by declaration).

| Tool | Median | Min | Result |
| --- | ---: | ---: | --- |
| **cbison 1.0.0** (`--check --stats`) | **11.34 ms** | 11.03 ms | 318 LALR(1) states; 76 shift/reduce resolved by precedence, 260 unresolved (default shift) |
| GNU Bison 2.3 | 24.96 ms | 22.26 ms | 63,648 B generated C parser |

cbison is **2.2x faster** than the 2006-era GNU Bison 2.3 that ships with macOS here. This
is not a claim against modern Bison 3.x (not installed on this machine); the comparison
baseline is the bison present on the system.

## Workload B — validating 2.1 MB of generated JSON

`examples/json.y` (cbison parser) + `examples/json.l` (cflex lexer), combined into one
C+ translation unit and built with `c+ --release --default`, validating a deterministic
2.10 MB JSON document with 361,651 values.

| Tool | Median | Throughput |
| --- | ---: | ---: |
| **cbison + cflex JSON validator** | **26.84 ms** | **78.2 MB/s** |
| CPython 3.15 `json.loads` (subprocess, includes start-up) | 87.39 ms | 24.0 MB/s |

The generated validator is **3.3x faster** (0.31x of CPython's wall time). The checker
binary is 51,720 B. CPython's number includes interpreter start-up (about 15 ms of the
87 ms); even against the pure `json.loads` call it stays slower than the table-driven
LALR parser.

## Reproducing

```sh
bash apps/cbison/build.sh --release
bash apps/cflex/build.sh --release
python3 benchmarks/cbison/bench.py --runs 5
```
