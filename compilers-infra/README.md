# compilers-infra

Four compiler / infrastructure building blocks written in C+ (`.cp`), built with
the C+ compiler `c+` v0.3.3-alpha and released as macOS arm64 binaries under
`dist/<project>/`.

| Project | What it is | Tests | Benchmark |
| --- | --- | ---: | --- |
| [python-parser](python-parser/) | zero-copy Python 3 lexer + parser → JSON / S-expression AST | 39 | [results.md](../benchmarks/python-parser/results.md) |
| [cplusdb](cplusdb/) | single-file Git-style record database: branches, 3-way merge, diff, restore, shell | 30 | [results.md](../benchmarks/cplusdb/results.md) |
| [rivet-actors](rivet-actors/) | durable actor runtime: mailboxes, timers, append-only state logs, TCP JSON-lines RPC | 23 | [results.md](../benchmarks/rivet-actors/results.md) |
| [stillroom-backend](stillroom-backend/) | minimal HTTP/1.1 JSON server with request arenas, items API, bench + stats endpoints | 24 | [results.md](../benchmarks/stillroom-backend/results.md) |

Run everything:

```sh
python3 -m pytest tests/python-parser tests/cplusdb tests/rivet-actors tests/stillroom-backend -q
```

`tools/termshot.m` is a small macOS CoreGraphics/CoreText helper that renders
captured terminal output to the PNGs in `docs/screenshots/<project>/`; each
`tools/shots-<project>.sh` rebuilds its project's screenshots from a live run.

Build layout for every project: `src/<project>.cp`, `build.sh` (macOS/Linux),
`build.ps1` (Windows; functional where the code is portable, otherwise documented
as unsupported with the reason), `run.sh`, `README.md`.
