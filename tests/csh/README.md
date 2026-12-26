# csh tests

End-to-end tests for the `csh` POSIX shell. Zero network access.

## Run

From the repository root:

```sh
python3 -m pytest tests/csh/test_csh.py -q
# or, through the project runner:
scripts/test-all.sh csh
```

The tests locate the binary at `apps/csh/bin/csh`; set `CSH_BIN=/path/to/csh`
to test a different build. Build first with `apps/csh/build.sh --release`.

## What is covered

- **CLI** — `--help`, `--version`, `--selftest`, `-c`, `-s`, stdin, script
  arguments, shebang execution, unknown options, missing script, flags.
- **Quoting and word expansion** — single/double quotes, backslashes, parameter
  operators (`:-`, `:=`, `:?`, `:+`, `#`, `##`, `%`, `%%`, length), arithmetic
  (precedence, assignment, `++`/`--`, ternary, bases, division by zero),
  command substitution (`$(...)`, backticks, nesting), tilde expansion, IFS
  splitting, special parameters (`$?`, `$$`, `$#`, `$@`, `$*`, `$-`).
- **Globbing** — `*`, `?`, bracket classes, hidden files, no-match literal
  fallback, quoted patterns, `set -f`, subdirectories.
- **Pipelines and redirections** — multi-stage pipelines, pipeline exit status,
  subshell semantics, `>`, `>>`, `<`, `2>`, `2>&1`, `&>`, `<>`, here-documents
  (`<<`, `<<-`, quoted delimiters, multiple in one pipeline), noclobber,
  redirecting builtins and compound commands, redirection errors.
- **Variables** — assignment, append, export to children, prefix assignments,
  `unset`, `readonly`, `local`, positional parameters.
- **Builtins** — `echo`, `printf`, `cd`/`pwd`/`OLDPWD`, `read`, `test`/`[`,
  `exit`, `shift`, `set`, `eval`, `source`/`.`, `exec`, `type`, `command`,
  `alias`/`unalias`, `umask`, `times`, `break`/`continue`/`return` errors.
- **Control flow and functions** — `if`/`elif`/`else`, `for`, `while`,
  `until`, `case` (alternatives, quoting, `(pattern)`), `&&`/`||`, `!`,
  subshell isolation, brace groups, multi-line compound commands, functions
  with recursion and `local`, value return via command substitution.
- **Exit codes and negative tests** — 127 command not found, 126 permission
  denied / directory, syntax errors (exit 2) for incomplete constructs and
  unmatched quotes, `set -e` exemptions, `set -u`, bad substitution, `-n`.
- **POSIX fixture scripts** (`fixtures/*.sh` with `.expected` outputs) — run
  through `csh` and compared with the expected output and, for the portable
  fixtures, with `/bin/sh` itself.
- **Interactive (pty-driven)** — prompts, line editing keys (cursor,
  backspace, Ctrl-A/E/U/K, left-arrow insert), history recall and persistence,
  tab completion for files, commands and directories, `PS2` continuation for
  loops and unterminated quotes, here-documents, `Ctrl-C` cancelling a line and
  interrupting a running command, `Ctrl-D` exit, background jobs + `jobs` +
  `wait`, `Ctrl-Z` stop + `bg` + `fg` + `%1` job specs, prompt expansion.

## Fixtures

`fixtures/quoting.sh`, `expansions.sh`, `control.sh`, `builtins.sh`,
`exitcodes.sh`, `io.sh` are POSIX shell scripts; each has a matching
`.expected` file recorded from `/bin/sh`. `builtins.sh` and `io.sh` receive a
temporary directory as `$1`.
