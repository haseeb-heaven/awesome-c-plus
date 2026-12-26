# ccplus tests

End-to-end tests for `ccplus` (the C11/C17 compiler frontend in `apps/ccplus`). Every test runs
the built binary in a subprocess, so nothing here mocks the compiler.

```sh
# build first (or let the test module build it for you)
bash apps/ccplus/build.sh

python3 -m pytest tests/ccplus -q
# or without pytest
python3 -m unittest discover -s tests/ccplus -v
```

`ccplus` is picked up from `apps/ccplus/bin/ccplus`; override with `CCPLUS_BIN=/path/to/ccplus`.

## What is covered

| Area | Where | What it asserts |
| --- | --- | --- |
| CLI | `TestCli` | `--help`, `--version`, `--selftest` (21 cases pass), exit codes (0/1/2), `-o`, stdin, `--verbose`, `--diagnostics-json`, `-Werror`, `-w`, `--max-errors` |
| Preprocessor | `TestPreprocessor` | object/function macros, nested expansion, `#` stringize, `##` paste, variadic + GNU comma elision, `#if`/`#elif`/`#ifdef`/`defined`, include guards + builtin `<stdio.h>`, `-I`, `-D`/`-U` ordering, `__LINE__`/`__FILE__`, `#pragma once`, `#error`/`#warning`, recursive macros, line continuations, comment removal |
| Lexer | `TestLexer` | `--tokens` kind/line/col output, integer/float/char/string literals, all operator spellings, adjacent string concatenation, unterminated literals |
| Corpus (integration) | `TestCorpus` | six real C programs (176–443 lines) check with zero diagnostics; JSON AST schema; expected functions and record layouts (`Map` size 24, `JsonValue` fields); `--dump-ast`, `--emit-ir`, `--symbols`, `--stats`; `--emit-c` round-trip re-checks cleanly |
| Semantics | `TestSemantics` | `sizeof` values (1/2/4/8), struct sizes/padding (`Mixed` = 24), typedef/enum resolution, function-pointer calls, pointer arithmetic and casts, static asserts, switch/labels, compound assignment, designated initializers, unused-variable warning |
| Negative | `TestNegative` | 34 fixtures in `negative/`: each header declares `/* expect-error: ... */` or `/* expect-warning: ... */`; tests assert exit code, severity, message substring and `file:line:col` format |

## Fixture format

`corpus/*.c` are normal C11 programs (they compile with `clang -std=c11 -fsyntax-only` too).
`corpus/json_mini.h` and `corpus/hashtable.h` exercise `#include "..."`.

`negative/*.c` start with a marker comment on line 1:

```c
/* expect-error: duplicate case value '2' */
```

The test reads that marker, runs the compiler on the file, and requires a diagnostic whose
message contains the marker text. Fixtures marked `expect-warning` must exit 0 and print the
warning (and fail with `-Werror`, covered by `TestCli`).
