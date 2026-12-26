# cflex — benchmark results

Run with `python3 benchmarks/cflex/bench.py --runs 7` on this Apple Silicon MacBook Pro
(macOS arm64), C+ 0.3.3-alpha, against **flex 2.6.4** (the system `/usr/bin/flex`) and
`clang -O2` for the flex-generated lexer. The machine is shared, so medians move a few
tens of percent between runs; both tools were measured in the same run, one after the other.

## Workload A — spec to DFA generation (160 rules)

A spec with 150 keyword rules, identifiers, numbers, six operators and a block-comment
start condition.

| Tool | Median | Min | Output |
| --- | ---: | ---: | --- |
| **cflex 1.0.0** (`--check --stats`) | 191.64 ms | 157.06 ms | 3,066 NFA states → 789 DFA states → **787 minimized**, 24 character classes, 18,888 table entries, 85,992 B of tables |
| flex 2.6.4 | 30.09 ms | 25.80 ms | 94,446 B generated C |

cflex spends time on the full NFA + subset construction + Moore minimization; it is
**6.4x slower** than flex at generation on this spec. (The 789 → 787 reduction shows that
this particular keyword-heavy spec is already nearly minimal; the classic redundancy
cases like `a|b|c|d|e` shrink 6 → 2 states, covered in `--selftest`.)

## Workload B — generated lexer throughput

Same token spec (20 keywords, identifiers, floats, integers, 18 operators/punctuation,
strings, comments, whitespace), 6.4 MB deterministic C-like corpus, 1,138,412 tokens.
Both binaries print the same token count before timing is accepted.

| Binary | Median | Throughput | Binary size |
| --- | ---: | ---: | ---: |
| **cflex-generated C+ lexer** (`c+ --release --default`) | 241.60 ms | **26.6 MB/s** | 116,088 B |
| flex-generated C lexer (`clang -O2`) | 64.72 ms | 99.4 MB/s | 52,744 B |

The C+ generated lexer is **3.73x slower** than the flex + clang lexer on this workload
and 2.2x larger. The generated scanner is a straightforward table-driven loop compiled in
C+ default safe mode (runtime bounds checks stay on); it reads the whole input once into
memory, then advances a DFA state per byte with longest-match backtracking to the last
accepting position. The flex-generated scanner uses the same algorithm but with flex's
compressed equivalence-class tables and `yy_flex_debug`-free inner loop compiled by
clang without the C+ runtime instrumentation.

Token counts were identical (1,138,412), so the comparison is like for like.

## Reproducing

```sh
bash apps/cflex/build.sh --release
python3 benchmarks/cflex/bench.py --runs 7
```
