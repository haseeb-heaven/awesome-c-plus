# cformat tests

End-to-end tests for the C+ `cformat` source formatter.

```sh
python3 -m pytest tests/cformat -q      # 67 tests
```

The suite builds `apps/cformat/bin/cformat` with `apps/cformat/build.sh` when
the binary is missing, then runs:

- **CLI basics** — `--help`, `--version`, `--selftest` (34 built-in cases).
- **Golden files** (`golden/*.in` → `*.expected`, plus `*.allman.expected`) —
  exact output for spacing, braces, pointers/casts, switch/case, comments,
  `fmt off`, preprocessor lines, C+ classes, declarations and wrapping. Each
  golden case also runs through stdin, as a file argument, and is formatted a
  second time to prove idempotency; `--check` on the expected output exits 0.
- **Idempotency on the real repo** — every `.cp`/`.hp` source under `apps/` and
  `games/` is formatted, formatted again, and must be byte-identical and
  error-free. A real C+ source (`apps/cgrep/src/cgrep.cp`) is formatted and
  then compiled with `c+` to prove the output is still valid C+.
- **`--check` exit codes** — 0 when clean, 1 when a change is needed, the file
  is never modified, `-q` silences the message, and stdin works.
- **`--diff`** — unified diff headers/hunks/removed/added lines, exit 1 on
  change, exit 0 and empty output when clean, input file untouched.
- **`-i/--in-place`** — rewrites the file, preserves its mode, prints
  `formatted <path>`, is a no-op the second time, honours `-q`, leaves no
  temporary files behind.
- **Options** — `--style`, `--indent`, `--width`, `--align`, `--max-blank-lines`,
  `--line-ending` (auto/CRLF/LF), `--dump-tokens`.
- **Negative tests** — unknown or malformed options (all exit 2 with a
  message), missing files, directories, conflicting modes (`-i --check`,
  `--check --diff`, `-i -`), and unterminated string / char literals and block
  comments (exit 2, `file:line:col` diagnostic, in-place leaves the file
  untouched).
- **Compile and run** — a C+ program using `class`, constructors, `switch`,
  loops, arrays, pointers and `printf` is formatted, compiled from both the
  original and the formatted source, and both binaries must print the same
  output.

## Golden files

| File | Covers |
| --- | --- |
| `basic.in` | includes, functions, `if`/`else`, spacing and indentation |
| `braces.in` | `else if` chains, nested blocks, single-statement bodies |
| `pointers.in` | pointers, casts, unary operators, declarations, assignment alignment |
| `switch.in` | `case`, `default`, labels and blocks |
| `comments.in` | leading, trailing, inline and multi-line comments, comment alignment |
| `fmt_off.in` | `// fmt off` … `// fmt on` preserved verbatim |
| `preprocessor.in` | `#include`, `#define`, continuation lines, conditional directives |
| `cplus_class.in` | C+ `class`, constructor, `drop()`, `self->`/`this->` |
| `declarations.in` | `typedef struct`, `enum`, array initialisers |
| `wrapping.in` | width-based line wrapping |

`*.allman.expected` files hold the Allman-style output for the same inputs.
