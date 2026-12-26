# Apps — compilers & infrastructure

Six compiler / infrastructure building blocks written in C+ (`.cp`), built with
the C+ compiler `c+` v0.3.3-alpha and released as macOS arm64 binaries under
`apps/<project>/dist/`.

| Project | What it is | Tests | Benchmark |
| --- | --- | ---: | --- |
| [python-parser](../../apps/python-parser/) | zero-copy Python 3 lexer + parser → JSON / S-expression AST | 39 | [results.md](../../benchmarks/python-parser/results.md) |
| [cplusdb](../../apps/cplusdb/) | single-file Git-style record database: branches, 3-way merge, diff, restore, shell | 30 | [results.md](../../benchmarks/cplusdb/results.md) |
| [rivet-actors](../../apps/rivet-actors/) | durable actor runtime: mailboxes, timers, append-only state logs, TCP JSON-lines RPC | 23 | [results.md](../../benchmarks/rivet-actors/results.md) |
| [stillroom-backend](../../apps/stillroom-backend/) | minimal HTTP/1.1 JSON server with request arenas, items API, bench + stats endpoints | 24 | [results.md](../../benchmarks/stillroom-backend/results.md) |
| [cflex](../../apps/cflex/) | lex/flex-style lexer generator: regex → NFA → DFA (subset construction) → minimized DFA → C+ lexer with longest match and start conditions | 72 | [results.md](../../benchmarks/cflex/results.md) |
| [cbison](../../apps/cbison/) | yacc/bison-style LALR(1) parser generator: grammar → LR(0) states + LALR lookaheads → conflict reports → C+ parser + header | 71 | [results.md](../../benchmarks/cbison/results.md) |

Run everything:

```sh
python3 -m pytest tests/python-parser tests/cplusdb tests/rivet-actors tests/stillroom-backend tests/cflex tests/cbison -q
```

`apps/tools/termshot.m` is a small macOS CoreGraphics/CoreText helper that renders
captured terminal output to the PNGs in `docs/screenshots/<project>/`; each
`apps/tools/shots-<project>.sh` rebuilds its project's screenshots from a live run.

Build layout for every project: `src/<project>.cp`, `build.sh` (macOS/Linux),
`build.ps1` (Windows; functional where the code is portable, otherwise documented
as unsupported with the reason), `run.sh`, `README.md`.
