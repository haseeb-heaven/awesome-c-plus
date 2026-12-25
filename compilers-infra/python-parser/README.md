# python-parser — a zero-copy Python 3 parser in C+

`python-parser` lexes and parses Python 3 source into a JSON or S-expression AST. Every
token and AST name/literal is a `Slice { const char *p; int len; }` that points into the
source buffer that was read once — nothing is copied or re-encoded. AST nodes are carved
out of a chunked bump arena, so a full parse of a 1000-line file performs a handful of
`malloc` calls in total.

```
$ python-parser --stats tests/python-parser/corpus/sample_1000.py
tokens: 6155
nodes: 3448
depth: 9
bytes: 23123
```

![python-parser AST output](../../docs/screenshots/python-parser/ast-output.png)

## What it supports

| Area | Coverage |
| --- | --- |
| Lexer | indentation (INDENT/DEDENT/NEWLINE), line continuation, comments, all operator forms, numbers (hex/bin/oct/underscores/exponents), strings incl. raw/byte/f-strings, triple quotes |
| Statements | `if/elif/else`, `while`, `for/else`, `try/except/else/finally`, `with`, `def` (async too), `class`, decorators, `return`, `yield`/`yield from`, `raise ... from`, `del`, `assert`, `global`, `nonlocal`, `import`, `from ... import`, `pass`, `break`, `continue`, `match`/`case` |
| Expressions | full precedence ladder, chained comparisons, ternary, lambdas, walrus `:=`, calls with `*args`/`**kwargs`, subscripts and slices, attribute access, list/dict/set/tuple literals and unpacking, all four comprehension forms plus generator expressions, `await`, `Starred` |
| AST | `Module`, `Arguments`/`Arg`, `keyword`, `comprehension`, `alias`, `WithItem`, `ExceptHandler`, `match_case`, `Unpack` (dict `**`) and the Python expression nodes — each with `line`/`col` |
| Errors | `file:line:col: SyntaxError: message` on stderr, exit code 1; exit code 2 for usage errors |

Deliberate simplifications (documented, tested):

* f-strings are kept **raw** as `Constant { kind: "fstring", value: <source lexeme> }` — no
  `JoinedStr`/`FormattedValue` decomposition yet (the lexeme, including its prefix, is
  preserved slice-for-slice).
* `match` patterns are parsed with the expression grammar (`Constant`, `BinOp` for `|`,
  `List`, `Dict`, `Call`, `Name`, plus `MatchAs` for `as`/capture) rather than Python's
  dedicated pattern node types.
* Python 3.15-only syntax is not supported: PEP 810 `lazy import`, PEP 701 same-quote
  nested f-strings, PEP 750 `t"..."` strings are read as plain string constants.

Against this machine's Python 3.15 standard library, 138 of 153 top-level `.py` modules
parse; the 15 failures are all `lazy import` or same-quote nested f-strings, both new in
3.15.

## Modern C+

The parser is Modern C+ in the default compiler mode (no `--legacy-c`);
`src/python_parser.cp` is built on the C+ SDK stdlib.

* **Arena** — the AST bump allocator is `AstArena`, a class wrapping a
  `stdlib_arena` (`stdlib/arena.hp`): `stdlib_arena_alloc` backs every node,
  field list and token array, and `stdlib_arena_do_reset` rewinds it between
  parses in `--bench` runs (`stdlib_arena_destroy` on `drop()`). A second
  `AstArena` holds the source buffer.
* **Text** — JSON, S-expression and `--bench`/`--stats` output are assembled in
  arena-backed `string<arena>` (`stdlib/ctl/string.hp`) instead of a hand-rolled
  realloc buffer; long identifiers (dotted names) are copied into the AST arena
  from a builder string.
* **Slices** — tokens and literal fields are borrowed `Slice {ptr, len}` views
  over the source buffer (no copying); the parser never frees or owns them.
* **Lifetimes** — `AstArena` instances are created in `main` and released at
  scope exit; the output builders are dropped after each emission.

## Build

Toolchain: the C+ compiler `c+` (v0.3.3-alpha). The SDK is expected on `PATH` or at
`~/.capy/work/cplus-sdk/bin`.

```sh
# macOS / Linux
./build.sh            # -> bin/python-parser
# Windows (PowerShell)
./build.ps1           # -> bin/python-parser.exe (C+ v0.3.3-alpha ships a Windows host build)
```

Only the C standard library is used (`stdio`, `stdlib`, `string`, `time`), so the same
source builds on every host C+ targets.

## Usage

```
python-parser [options] [file.py | -]
  --json      emit the AST as JSON (default)
  --sexp      emit the AST as an S-expression
  --tokens    print the token stream (line:col kind text)
  --stats     print token/node counts
  --bench N   parse the input N times in-process and print timing
  -e CODE     parse CODE instead of a file
  -h --help   show this help
```

```sh
python-parser program.py                # JSON AST on stdout
python-parser --sexp program.py         # (Module :body ((Assign ...)))
cat program.py | python-parser -        # stdin
python-parser -e 'total = a * (b + 1)'  # inline source
echo 'x = 1' | python-parser --tokens   # token dump
python-parser broken.py                 # broken.py:2:5: SyntaxError: invalid syntax (...)
```

Example JSON (one line per parse, keys ordered `type, line, col, fields...`):

```json
{"type":"Module","line":1,"col":1,"body":[{"type":"Assign","line":1,"col":1,
 "targets":[{"type":"Name","line":1,"col":1,"id":"x"}],
 "value":{"type":"Constant","line":1,"col":5,"kind":"number","value":"1"}}]}
```

## Run in the browser (WebAssembly)

Built to `web/wasm/python-parser.wasm` by `web/build-wasm.sh` from this same
source (`c+ --emit-c` → `clang --target=wasm32 -nostdlib` + `web/wasm_shim`),
so the lexer, parser and AST printers are unchanged. Files are served from the
shim's in-memory file system.

Try it in `web/index.html`: `python-parser --stats /demo.py`,
`python-parser --json /demo.py`, `python-parser --sexp /demo.py`.

## Tests

```sh
python3 -m pytest tests/python-parser -q      # 39 tests
```

The suite parses a six-file corpus, compares node-type histograms and every
function/class definition (name + line) against CPython 3.15's own `ast.parse`, checks
the S-expression emitter's balance, the error corpus (line and column for each broken
file) and the CLI surface. See `tests/python-parser/README.md`.

## Benchmark

Input: `tests/python-parser/corpus/sample_1000.py` (793 lines, 23.1 KB, 6155 tokens,
3448 C+ AST nodes). Apple M2, macOS 27.2.1, Python 3.15.3, 15 runs, medians.

| Measurement | median ms | throughput |
| --- | ---: | ---: |
| C+ `python-parser --bench` (in-process parse) | 2.26 | 10.2 MB/s |
| CPython 3.15 `ast.parse` (in-process) | 3.49 | 6.6 MB/s |
| CPython `ast.parse` + `ast.walk` (in-process) | 6.12 | 3.8 MB/s |
| C+ `python-parser` (subprocess incl. JSON output) | 12.95 | 1.8 MB/s |
| CPython `ast.parse` (fresh subprocess) | 25.33 | 0.9 MB/s |

C+ is ~1.5x faster than CPython on the parse itself and ~2x faster end-to-end as a
CLI because the process starts in a fraction of a Python interpreter's time. Full table
with min/mean/stdev in `benchmarks/python-parser/results.md`; re-measure with:

```sh
python3 benchmarks/python-parser/bench.py --write
```

## Screenshots

| | |
| --- | --- |
| ![AST output](../../docs/screenshots/python-parser/ast-output.png) | ![tokens and benchmark](../../docs/screenshots/python-parser/tokens-and-bench.png) |
| JSON / S-expression output and a line:col error | token stream, `--bench`, CPython comparison |

## Files

```
src/python_parser.cp        lexer + parser + emitters (single file, ~1900 lines)
build.sh / build.ps1        build scripts
../../tests/python-parser/  pytest suite, corpus and sample generator
../../benchmarks/python-parser/  bench.py + results.md
```
