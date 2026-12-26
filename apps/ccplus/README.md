# ccplus — a C11/C17 compiler frontend in Modern C+

`ccplus` is a real C compiler front end written in **C+**: it preprocesses, lexes, parses,
type-checks and analyses C11/C17 translation units, emits precise `file:line:col` diagnostics
with source carets, and can print the typed AST in five forms (indented tree, JSON, typed
S-expression IR, regenerated C, symbol table) plus frontend statistics.

It is a front end — semantic analysis and diagnostics only. It does not generate machine code
(see the [compatibility matrix](#compatibility-matrix) for what is and is not implemented).

![ccplus self test, version and statistics](../../docs/screenshots/ccplus/selftest.png)

## Why C+

The whole compiler front end (preprocessor, lexer, parser, type checker, emitters, CLI) is
about 9,000 lines of Modern C+ across one `.cp` driver and eight `.hp` modules, built by the
C+ 0.3.3-alpha compiler in a single translation unit. C+ gives the tool what a compiler front
end needs — pointers, structs, function pointers, `goto` — while its checked allocator
(`stdlib_alloc`/`stdlib_realloc` from `stdlib/error.hp`) and class support keep the resource
handling tidy. The release binary is ~270 KB and starts in a few milliseconds.

## Build and run

```sh
bash apps/ccplus/build.sh                 # macOS / Linux -> bin/ccplus, dist/ccplus-<os>-<arch>
apps/ccplus/bin/ccplus --selftest         # 21 built-in frontend checks
apps/ccplus/bin/ccplus file.c             # preprocess + parse + type-check
apps/ccplus/bin/ccplus --stats file.c     # token / node / type / timing statistics
```

Windows: `build.ps1` documents the build but the C+ 0.3.3-alpha toolchain has no native Windows
release — run `wsl bash apps/ccplus/build.sh` inside WSL2 (the `.ps1` fails with that
explanation instead of pretending to work).

Release binary: `apps/ccplus/dist/ccplus-macos-arm64`.

## Usage

```
ccplus [OPTIONS] FILE...

  -I DIR                add a directory to the #include search path
  -D NAME[=VALUE]       define a preprocessor macro     -U NAME   undefine one
  -E, --preprocess      print the preprocessed translation unit and stop
  --tokens              dump the preprocessed token stream
  --dump-ast            print the type-annotated AST as an indented tree
  --emit-json           print the typed AST as JSON (parseable by json.loads)
  --emit-ir             print a typed S-expression IR
  --emit-c              regenerate normalized C from the AST (round-trips through ccplus)
  --symbols             print the symbol table (scope, kind, name, type)
  --stats               print source/token/AST/timing statistics
  -o FILE               write the primary output to FILE
  -Werror / -w          warnings as errors / suppress warnings
  --max-errors=N        stop after N errors (default 20)
  --diagnostics-json    diagnostics as JSON lines
  --color=WHEN          auto | always | never
  --no-builtin-headers  do not fall back to the built-in libc declaration headers
  -                     read the translation unit from standard input
  --help, --version, --selftest
```

Exit status: `0` clean (warnings allowed), `1` diagnostics reported errors, `2` usage or I/O error.

### Examples

```sh
$ ccplus tests/ccplus/corpus/ringbuf.c && echo clean
clean

$ ccplus --verbose tests/ccplus/corpus/ringbuf.c
ccplus: tests/ccplus/corpus/ringbuf.c: 9 functions, 14 variables, 7 typedefs, 0 errors, 0 warnings

$ ccplus tests/ccplus/negative/duplicate_case_value.c
tests/ccplus/negative/duplicate_case_value.c:6:5: error: duplicate case value '2'
        case 2:
        ^
1 diagnostics (1 errors, 0 warnings)

$ ccplus -E -DFEATURE=1 src.c            # preprocessed source
$ ccplus --emit-json file.c | jq .records
$ ccplus --stats file.c
ccplus statistics
  input               tests/ccplus/corpus/json_mini.c
  source lines        443
  preprocessed tokens 4296
  macro expansions    53
  include files       10
  ast nodes           1829
  types created       807
  records             9
  functions           18
  variables           39
  typedefs            10
  diagnostics         0 (0 errors, 0 warnings)
  elapsed             3.145 ms
  throughput          140859 lines/s, 1365978 tokens/s
```

## What is implemented

### Preprocessor
- Line splicing (`\` + newline), `//` and `/* */` comments, blank directives.
- `#include "local.h"` (relative to the including file, then `-I`), `#include <...>` (`-I`, then
  the built-in libc headers), computed includes via macros, include-depth limit (64),
  `#pragma once`, include guards.
- `#define` object-like and function-like macros, `#` stringize, `##` token paste (with
  re-lexing of the pasted token), variadic `...`/`__VA_ARGS__` and the GNU `, ## __VA_ARGS__`
  comma elision, `#undef`, redefinition warnings, recursion guard (hide sets).
- `#if` / `#ifdef` / `#ifndef` / `#elif` / `#else` / `#endif` with full integer constant
  expression evaluation (`defined`, nested macro expansion, all C operators, `?:`).
- `#error`, `#warning`, `#line` (line adjustment), `#pragma` (ignored except `once`).
- Predefined macros: `__LINE__`, `__FILE__`, `__STDC__`, `__STDC_VERSION__` (201710L),
  `__STDC_HOSTED__`, `__CCPLUS__`, `__x86_64__`, `__LP64__`, `__unix__`, plus `-D`/`-U` in
  command-line order.
- 19 built-in libc declaration headers (`stdio.h`, `stdlib.h`, `string.h`, `stddef.h`,
  `stdint.h`, `stdbool.h`, `stdarg.h`, `ctype.h`, `math.h`, `limits.h`, `errno.h`, `assert.h`,
  `time.h`, `inttypes.h`, `float.h`, `stdnoreturn.h`, `unistd.h`, …) embedded in the binary so
  real C programs check without any SDK include path.

### Lexer
- All C11 keywords, identifiers, integer constants (decimal, hex, octal, binary; `u/U/l/L/LL`
  suffixes), floating constants (decimal, fraction, exponent, `f` suffix), character constants
  with escapes (`\n`, `\t`, `\x41`, `\101`, …), string literals with adjacent-literal
  concatenation, every C11 punctuator (longest match, incl. `...`, `<<=`, `>>=`, `->`, `##`).
- Accurate file/line/column for every token; errors for unterminated strings/chars/comments
  and stray characters.

### Parser (recursive descent, full C11 core grammar)
- Declarations: storage classes (`typedef`, `extern`, `static`, `auto`, `register`, `inline`,
  `_Noreturn`), qualifiers (`const`, `volatile`, `restrict`), all base types, `struct`/`union`
  (tags, forward declarations, anonymous aggregates, bitfields), `enum` with explicit values,
  pointers/arrays/functions and arbitrarily nested declarators including function pointers
  (`int (*fp)(int)`, `int (*g(int))(int)`, arrays of function pointers), `_Alignas`,
  `_Static_assert`.
- Initializers: scalar, brace lists, nested aggregates, designated initializers (`.field`,
  `[index]`), string literal initialization of char arrays.
- Statements: compound, expression, `if/else`, `switch/case/default`, `while`, `do/while`,
  `for` (with C99 declaration), `break`, `continue`, `return`, `goto`/labels, empty.
- Expressions: the full precedence ladder — comma, assignment and compound assignment,
  conditional, `||`, `&&`, bitwise, equality, relational, shifts, additive, multiplicative,
  casts, unary, `sizeof` (type and expression), `_Alignof`, prefix/postfix `++`/`--`, calls,
  subscript, `.` and `->`, compound literals.
- Error recovery: a bad declaration or statement is skipped and parsing continues, so one run
  reports several independent problems (bounded by `--max-errors`).

### Type checker and semantic analysis
- Scoped symbol table (file, function/parameter, block, `for` scopes); `typedef` name
  resolution, enum constants, variable/parameter/function/typedef symbols.
- Full type model: `void`, `_Bool`, signed/unsigned `char`/`short`/`int`/`long`/`long long`,
  `float`/`double`/`long double`, pointers, arrays, functions (prototype and unprototyped),
  `struct`/`union` with layout (size + alignment + bitfields), `enum`, typedefs, qualifiers.
- Usual arithmetic conversions and integer promotions, array/function decay, pointer
  arithmetic (`ptr ± int`, `ptr - ptr`), lvalue and modifiability checks, constness checks.
- Assignability checks for assignment, initialization, `return`, and call arguments (including
  null pointer constants); arity and variadic checks against prototypes.
- Struct/union member lookup (including anonymous members), member-access errors.
- Control-flow checks: `break`/`continue` placement, `case`/`default` placement, duplicate
  case values, duplicate `default`, duplicate labels, `goto` to undefined labels, duplicate
  parameter names, duplicate fields, duplicate enumerators.
- Constant folding for array sizes, enum values, bitfield widths, case labels and
  `_Static_assert`; incomplete-type checks (`sizeof`, fields, variables, parameters).
- Warnings: unused local variables, non-void function returning no value, `return value;` in a
  void function, missing return value. (`-Werror` promotes warnings to errors.)

### Diagnostics
`file:line:col: error|warning|note: message`, followed by the offending source line and a caret
at the column, a final `N diagnostics (E errors, W warnings)` line, optional ANSI colours
(`--color`), and `--diagnostics-json` for tooling.

## Compatibility matrix

Honest coverage of C11/C17 against `ccplus` 1.0.0:

| Area | Feature | Status |
| --- | --- | --- |
| Preprocessor | object/function macros, `#`, `##`, variadic, conditionals, includes, `#pragma once` | ✅ |
| Preprocessor | `_Pragma`, `#include_next`, `__has_include`, digraphs/trigraphs | ❌ not implemented |
| Lexer | keywords, literals, punctuators, escapes, string concatenation | ✅ |
| Lexer | `_Complex`/`_Imaginary` types, universal character names in identifiers | ❌ rejected with a diagnostic |
| Parser | declarators, structs/unions/enums, bitfields, designated initializers, all statements | ✅ |
| Parser | `_Generic` selection expressions | ❌ not parsed |
| Parser | K&R (unprototyped) function *definitions* | ❌ prototypes only |
| Parser | variable-length arrays (runtime sizes) | ❌ only integer constant expressions |
| Parser | inline `asm`, GNU `__attribute__`, `__extension__`, `__typeof__` | ❌ not supported |
| Types | C11 type system, promotions/conversions, pointer arithmetic, const, struct layout | ✅ |
| Types | `long double` treated as 16-byte storage; no extended-precision semantics | ⚠️ storage/size only |
| Types | int-to-pointer / pointer-to-int conversions without a cast | ❌ diagnosed (not silently allowed) |
| Semantics | scopes, redefinitions, arity/type checks, control flow, labels, switch cases | ✅ |
| Semantics | definite-assignment / uninitialized-use analysis | ❌ not implemented |
| Semantics | full escape-sequence validation in string literals | ⚠️ basic validation |
| Output | AST tree, typed JSON, typed IR, regenerated C, symbols, statistics | ✅ |
| Output | machine code / object files / optimisation | ❌ front end only (no codegen) |
| Headers | built-in minimal libc declaration headers (19) | ✅ |
| Headers | parsing the real macOS SDK / glibc headers | ❌ not supported (GNU extensions) |

## Tests

```sh
python3 -m pytest tests/ccplus -q          # 54 tests, 58 subtests, all end-to-end
```

- **Unit** — preprocessor directives, macro expansion (`#`, `##`, variadic, recursion),
  `#if` evaluation, `-D`/`-U` ordering, `__LINE__`/`__FILE__`, `#pragma once`, operator and
  literal lexing via `--tokens`.
- **Integration** — six real C programs in `tests/ccplus/corpus/` (a JSON parser, a hash table,
  sorting algorithms, a bytecode VM, a ring buffer, an expression evaluator; 176–443 lines each)
  must check with zero diagnostics and produce a JSON AST with the expected functions and
  record layouts; `--emit-c` output must re-check cleanly (round-trip).
- **End-to-end** — `--help`, `--version`, `--selftest`, `--dump-ast`, `--emit-json`, `--emit-ir`,
  `--emit-c`, `--symbols`, `--stats`, `-o`, stdin, `-E`, error exit codes and JSON diagnostics.
- **Negative** — 34 fixtures in `tests/ccplus/negative/` (32 errors, 2 warnings) each assert the
  exit code, the diagnostic severity, the exact message substring and the `file:line:col`
  format; recovery cases check that independent errors are all reported.

## Benchmark

`python3 benchmarks/ccplus/bench.py --write` measures five runs per file (median wall time) over
the corpus plus a generated 8,017-line C file, and compares against `clang -fsyntax-only`.

| File | Lines | ccplus (ms) | clang -fsyntax-only (ms) |
| --- | ---: | ---: | ---: |
| tests/ccplus/corpus/json_mini.c | 443 | 16.86 | 612.8 |
| tests/ccplus/corpus/hashtable.c | 190 | 16.09 | 297.0 |
| tests/ccplus/corpus/sorting.c | 188 | 26.39 | 512.1 |
| tests/ccplus/corpus/vm.c | 207 | 9.64 | 348.7 |
| tests/ccplus/corpus/ringbuf.c | 120 | 17.41 | 317.4 |
| tests/ccplus/corpus/expr_eval.c | 176 | 19.08 | 278.0 |
| large_generated.c (generated) | 8017 | 433.07 | 390.4 |
| **total** | **9341** | **538.54** | **2756.4** |

Full numbers, environment and caveats: [benchmarks/ccplus/results.md](../../benchmarks/ccplus/results.md).
Summary: ccplus processes **~17,300 lines/s / ~132,000 preprocessed tokens/s** overall
(about 18,500 lines/s on the large file). On the single 8,017-line file, `clang -fsyntax-only`
is faster (390 ms vs 433 ms — ccplus is ~1.11x **slower** there); the small-file total is
dominated by clang's per-invocation startup and SDK header parsing, while ccplus uses embedded
declaration headers.

## Screenshots

| | |
| --- | --- |
| ![self test](../../docs/screenshots/ccplus/selftest.png) | ![AST output](../../docs/screenshots/ccplus/ast-output.png) |
| `--version`, `--selftest`, `--stats` | JSON AST and type-annotated AST dump |
| ![diagnostics](../../docs/screenshots/ccplus/diagnostics.png) | |
| Diagnostics with carets and the symbol table | |

Rebuild them from a live run with `bash apps/tools/shots-ccplus.sh`.

## Layout

```
apps/ccplus/
  src/ccplus.cp     CLI, self tests, pipeline driver
  src/cc_util.hp    allocator, string buffer, tokens, sources, diagnostics
  src/cc_lex.hp     preprocessing-token lexer
  src/cc_builtin.hp embedded libc declaration headers
  src/cc_pp.hp      preprocessor (macros, conditionals, includes, #if evaluator)
  src/cc_type.hp    type arena, records, compatibility, type printing
  src/cc_ast.hp     AST nodes, constructors, symbol table
  src/cc_parse.hp   recursive-descent parser + parse-time constant folding
  src/cc_check.hp   semantic analysis and type checker
  src/cc_emit.hp    AST dump, JSON, C regeneration, typed IR, symbols
  build.sh build.ps1 run.sh README.md
  bin/ dist/        build outputs (bin/ ignored)
```
