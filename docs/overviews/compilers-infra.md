# Apps — compilers & infrastructure

Eleven compiler / infrastructure building blocks written in C+ (`.cp`), built with
the C+ compiler `c+` v0.3.3-alpha and released as macOS arm64 binaries under
`apps/<project>/dist/`.

| Project | What it is | Tests | Benchmark |
| --- | --- | ---: | --- |
| [cpython](../../apps/cpython/) | zero-copy Python 3 lexer + parser → JSON / S-expression AST | 47 | [results.md](../../benchmarks/cpython/results.md) |
| [ccplus](../../apps/ccplus/) | C11/C17 compiler frontend: preprocessor, lexer, parser, type checker, diagnostics, JSON/IR/C emitters | 54 | [results.md](../../benchmarks/ccplus/results.md) |
| [cshell-parser](../../apps/cshell-parser/) | POSIX shell lexer + parser → AST, pretty-printer, `file:line:col` diagnostics | 52 | [results.md](../../benchmarks/cshell-parser/results.md) |
| [csql-parser](../../apps/csql-parser/) | SQL lexer + parser (SELECT/DML/DDL/CTE/joins/windows) → AST, pretty-printer, diagnostics | 59 | [results.md](../../benchmarks/csql-parser/results.md) |
| [cplusdb](../../apps/cplusdb/) | single-file Git-style record database: branches, 3-way merge, diff, restore, shell | 23 | [results.md](../../benchmarks/cplusdb/results.md) |
| [rivet-actors](../../apps/rivet-actors/) | durable actor runtime: mailboxes, timers, append-only state logs, TCP JSON-lines RPC | 34 | [results.md](../../benchmarks/rivet-actors/results.md) |
| [stillroom-backend](../../apps/stillroom-backend/) | minimal HTTP/1.1 JSON server with request arenas, items API, bench + stats endpoints | 38 | [results.md](../../benchmarks/stillroom-backend/results.md) |
| [cformat](../../apps/cformat/) | token-based C+ source formatter: K&R/Allman, spacing, width wrapping, alignment, `--check`/`--diff`/in-place, `// fmt off` | 67 | [results.md](../../benchmarks/cformat/results.md) |
| [cflex](../../apps/cflex/) | lex/flex-style lexer generator: regex → NFA → DFA (subset construction) → minimized DFA → C+ lexer with longest match and start conditions | 72 | [results.md](../../benchmarks/cflex/results.md) |
| [cbison](../../apps/cbison/) | yacc/bison-style LALR(1) parser generator: grammar → LR(0) states + LALR lookaheads → conflict reports → C+ parser + header | 71 | [results.md](../../benchmarks/cbison/results.md) |
| [ckafka](../../apps/ckafka/) | single-binary event-streaming broker + producer/consumer CLI: partitioned topics, log segments with offset indexes, consumer groups, retention, binary TCP protocol | 30 + 51 selftest | [results.md](../../benchmarks/ckafka/results.md) |

Run everything:

```sh
python3 -m pytest tests/cpython tests/ccplus tests/cplusdb tests/rivet-actors tests/stillroom-backend tests/cformat tests/cflex tests/cbison tests/cshell-parser tests/csql-parser tests/ckafka -q
```

`apps/tools/termshot.m` is a small macOS CoreGraphics/CoreText helper that renders
captured terminal output to the PNGs in `docs/screenshots/<project>/`; each
`apps/tools/shots-<project>.sh` rebuilds its project's screenshots from a live run.

Build layout for every project: `src/<project>.cp`, `build.sh` (macOS/Linux),
`build.ps1` (Windows; functional where the code is portable, otherwise documented
as unsupported with the reason), `run.sh`, `README.md`.
