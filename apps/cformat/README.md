# cformat — a token-based C+ source formatter

`cformat` formats C+ source (`.cp`, `.hp`, and plain C) from a token stream:
canonical spacing, K&R or Allman braces, indentation, wrapping at a column
limit, alignment of consecutive assignments and trailing comments, and
`// fmt off` regions that are copied verbatim. It can check (`--check`), show a
unified diff (`--diff`) or rewrite files in place (`-i`).

![cformat terminal session: version, unified diff, in-place format, --check, selftest and benchmark](../../docs/screenshots/cformat/session.png)

## Why C+

C+ is C17 plus `class`, `resource struct`, `managed`, `owned` and `auto`.
A formatter only needs an exact token stream (comments, preprocessor lines,
line continuations and C+ keywords included) plus deterministic layout rules,
which is a good fit for a small, dependency-free C+ program: the whole formatter
is ~2,000 lines of Modern C+ in `src/`, has no third-party libraries, builds a
150 KB binary, and formats a 4,000-line file in under 20 ms of CPU time.

## Build and run

```sh
bash apps/cformat/build.sh              # macOS / Linux -> bin/cformat + dist/cformat-macos-arm64
apps/cformat/bin/cformat --version      # cformat 1.0.0 (C+ source formatter, built with C+ 0.4.0-alpha)
apps/cformat/bin/cformat --help
apps/cformat/bin/cformat --selftest     # 34 built-in self-tests
```

`build.sh` honours `$CPLUS` (defaults to `~/.capy/work/cplus-sdk-0.4.0/bin/c+`, then
`c+` on `PATH`) and takes `--release` (default) or `--debug`.

Windows: `build.ps1` compiles `bin\cformat.exe` with the C+ Windows SDK and
copies a release build to `dist\cformat-windows-x86_64.exe`. It is the same
portable C17/C+ source, but has not been run on a Windows machine in this
repository (the CI runners are macOS and Linux).

Linux: the same `build.sh` works wherever `c+` is installed; the source uses
only the C standard library and POSIX `rename`/`stat`.

## Usage

```sh
cformat [options] [file ...]        # format to stdout (or in place with -i)
cformat - < file.cp                 # stdin -> stdout
cformat -i src/*.cp                 # rewrite in place (atomic replace, keeps mode)
cformat --check src/main.cp         # exit 1 when the file would change
cformat --diff src/main.cp          # unified diff (exit 1 when it would change)
cformat --style allman --indent 4 src/main.cp
cformat --width 100 --align assignments src/main.cp
cformat --dump-tokens src/main.cp   # diagnostic: line:col KIND text
```

### Options

| Option | Meaning |
| --- | --- |
| `-i`, `--in-place` | rewrite each file in place (temp file + rename, mode preserved) |
| `--check` | print nothing on success; exit 1 if a file would change |
| `--diff` | print a unified diff (Myers) with `a/` and `b/` labels; exit 1 on change |
| `--style knr\|allman` | brace style, default `knr` |
| `--indent N` | spaces per level, default 4 (1..16) |
| `--width N` | column limit for wrapping, default 80 (20..500) |
| `--align all\|comments\|assignments\|none` | consecutive alignment, default `all` |
| `--max-blank-lines N` | maximum consecutive blank lines kept, default 1 (0..10) |
| `--line-ending auto\|lf\|crlf` | output line endings; `auto` preserves the file's (default) |
| `--dump-tokens` | print the token stream instead of formatting |
| `-q`, `--quiet` | suppress per-file messages |
| `-h`, `--help` / `-V`, `--version` | help / version |
| `--selftest` | run the built-in formatter tests and exit |

Exit status: `0` success (or nothing to change), `1` changes needed under
`--check`/`--diff`, `2` usage, I/O or lex error. In-place mode never rewrites a
file that fails to lex.

## Formatting rules

- **Indentation** is normalised to `--indent` spaces per level; tabs and
  stray indentation in the input are replaced.
- **Braces**: K&R (`if (x) {`) or Allman (`if (x)` / `{` on the next line),
  including `} else {` / `} while (cond);`. Empty K&R blocks collapse to `{}`.
- **Statements**: `if`/`for`/`while`/`else` bodies without braces go on their
  own indented line; `else` binds to the nearest `if`.
- **Switch**: `case`/`default` labels sit one level inside the switch and their
  bodies one level further; a `{` directly after a label stays on the label line
  in K&R style.
- **Labels**: `goto` labels are dedented one level.
- **Spacing**: binary operators have spaces around them, unary operators and
  casts stay tight (`-1`, `*p`, `&x`, `(char **)0`), `,` and `;` are followed
  by one space, `for (…; …; …)` headers stay on one line, function calls are
  `foo(a, b)` while control keywords are `if (a)`.
- **Pointers**: `int *p`, `char **argv`, `const char *name` in declarations and
  parameters; multiplication keeps its spaces (`a * b`).
- **Initialisers**: compact `{1, 2, 3}` and nested `{{1, 2}, {3, 4}}`.
- **Wrapping**: a logical line that exceeds `--width` is broken at the last
  comma, binary operator or open parenthesis that fits; continuations are
  indented one level. The same input always breaks the same way, so the output
  is idempotent.
- **Alignment**: runs of consecutive single-line assignments have their `=`
  aligned; runs of consecutive trailing `//` comments are aligned to one
  column. Both are disabled with `--align none`.
- **Blank lines** collapse to `--max-blank-lines`; trailing whitespace is
  removed and the file ends with a single newline.
- **Comments**: leading comments are re-indented to the current level,
  multi-line `/* … */` block comments keep their `*` alignment, inline block
  comments stay inline, and trailing line comments stay attached to their line.
- **Preprocessor lines** (`#include`, `#define`, `#if`, …) are copied verbatim
  at column 0, including backslash continuations and the trailing comment.
- **`// fmt off`** … **`// fmt on`** (also `// fmt: off`/`// fmt: on` and
  `clang-format off/on`) copies everything between the markers byte-for-byte.
- **Idempotence**: formatting formatted output is a no-op; the test suite checks
  this on every golden file and on every C+ source in the repository.

## Compatibility matrix

Honest coverage of C+ and C constructs:

| Construct | Support | Notes |
| --- | --- | --- |
| Functions, `if`/`else`, `for`, `while`, `do`, `switch`, `goto` | ✅ | single-statement bodies indented on their own line |
| `class` with fields, constructors, `drop()`, `self->`/`this->` methods | ✅ | formatted like structs with function bodies |
| `struct`, `union`, `enum`, `typedef` | ✅ | `} Name;` stays on the closing line |
| Pointers, arrays, casts, function-pointer parameters | ✅ | declarator-vs-expression star decided from declaration context |
| Initialiser lists (nested, designated `[i] = v`, `.field = v`) | ✅ | compact braces, wrapped at commas |
| Ternary `?:`, bitfields, `sizeof`, `_Static_assert` | ✅ | spaced operators |
| Line comments, block comments, inline block comments | ✅ | comment text is never reflowed |
| Preprocessor directives and macro bodies | ✅ preserved verbatim | not reformatted or sorted |
| `// fmt off` … `// fmt on` regions | ✅ verbatim | do not contain unbalanced braces (context tracking pauses) |
| CRLF and LF input | ✅ | preserved by default, `--line-ending` can force one |
| Very long string literals or comments | ⚠️ not broken | a token that alone exceeds `--width` stays on its line |
| Continuation alignment to an open parenthesis | ❌ not implemented | continuations use one extra indent level |
| Reflowing/wrapping comment paragraphs | ❌ not implemented | comments are copied verbatim |
| Sorting or merging `#include`s | ❌ not implemented | |
| Configuration files (`.cformat`, `.clang-format`) | ❌ not implemented | all options are command-line flags |
| Tab indentation output | ❌ not implemented | output always uses spaces |
| Macros with unbalanced braces inside `fmt off` | ⚠️ | indentation after the region may be off; outside regions normal tokens are tracked |
| C++ templates / Objective-C / other languages | ❌ out of scope | C+ is C17 with classes; only C/C+ tokens are understood |
| Multi-line macro calls (not a `#define`) | ⚠️ | joined onto one wrapped line like any other call |

The formatter changes whitespace only — it never reorders, adds or removes
non-whitespace tokens (verified by the compile-and-run test, which compiles the
original and formatted program and compares their output).

## Tests

```sh
python3 -m pytest tests/cformat -q          # 67 tests
python3 -m unittest discover -s tests/cformat -p 'test_*.py'   # not applicable (pytest)
bash scripts/test-all.sh cformat            # root runner
```

`tests/cformat/` contains golden files (`golden/*.in` → `*.expected`, plus
`*.allman.expected`), idempotency checks on every golden file and on all 70 C+
sources in the repo, `--check` exit-code tests, `--diff` content tests,
in-place and option tests, negative tests (bad flags, missing files,
directories, unterminated strings/characters/comments, conflicting modes) and
a compile-and-run test that formats a C+ program with a class, a switch, loops
and arrays and verifies the formatted program builds with `c+` and prints the
same output as the original.

`--selftest` runs 34 built-in golden/idempotency/error/lexer/diff checks and
prints `PASS …` lines; it exits non-zero if any fails.

## Benchmark

Full numbers and method: [benchmarks/cformat/results.md](../../benchmarks/cformat/results.md).
Repro: `python3 benchmarks/cformat/bench.py`.

Corpus: 4,083 lines / 121,040 bytes of generated C+, median of 15 end-to-end
process runs on this Apple M2 MacBook Pro (macOS arm64), release build:

| Metric | cformat (C+) | clang-format 17.0.4 (`--style=LLVM`) | C+ / clang-format |
| --- | ---: | ---: | ---: |
| Median wall time | 38.11 ms | 856.09 ms | 0.04x (22.5x faster) |
| Median CPU time | 13.52 ms | 95.91 ms | 0.14x (7.1x faster) |
| Throughput (wall) | 3.03 MB/s (107k lines/s) | 0.13 MB/s | 22.5x |
| Peak RSS | 4.0 MiB | 32.1 MiB | 0.13x |
| Binary size | 150,328 bytes | 3,099,968 bytes | 0.05x |

Startup for a 1-line file: 18.87 ms median (2.73 ms CPU). All 70 C+ sources in
the repository format cleanly and idempotently in 1,275 ms end to end (55
files/s, one process per file). clang-format is a throughput baseline only —
the tools' layouts differ by design, so outputs are not compared.

## Implementation

| File | Role |
| --- | --- |
| `src/cformat.cp` | CLI: options, `--check`/`--diff`/`-i`, stdin, `--dump-tokens`, exit codes |
| `src/cf_lex.hp` | Tokenizer: identifiers, numbers, string/char literals (with prefixes), punctuators, comments, whole preprocessor lines, positions |
| `src/cf_fmt.hp` | Formatter: context stack (blocks, parens, brackets, initialisers, single-statement bodies), spacing, braces, indentation, width-aware line builder, alignment pass, `fmt off`, rendering |
| `src/cf_diff.hp` | Myers shortest-edit-script and unified-diff hunk renderer |
| `src/cf_selftest.hp` | The 34 `--selftest` cases |
| `src/cf_util.hp` | Growable buffers, file read and atomic write helpers |

The formatter is a single pass over the tokens (with small lookahead for
`else`, single-statement bodies and casts), then two linear alignment passes
over the produced lines. No parse tree is built, which keeps it robust on
partial or unusual C+ code while still handling all of the language's
constructs used in this repository.
