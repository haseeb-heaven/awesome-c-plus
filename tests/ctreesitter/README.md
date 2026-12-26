# ctreesitter tests

End-to-end and negative tests for the C+ `ctreesitter` incremental parser.
They drive the real binary through its CLI (built automatically with
`apps/ctreesitter/build.sh` if `apps/ctreesitter/bin/ctreesitter` is missing).

```sh
python3 -m pytest tests/ctreesitter -q
# or, without pytest:
python3 -m unittest discover -s tests/ctreesitter -t tests/ctreesitter -p 'test_*.py'
# the root runner picks this project up as well:
scripts/test-all.sh ctreesitter
```

Files:

- `test_cli.py` — `--help`/`--version`, grammar listing and `check-grammar`
  (valid plus five rejected specs), JSON and C parse output (s-expression and
  JSON with byte ranges/fields/points), stdin, extension inference, malformed
  input diagnostics and exit codes, error-recovery coverage.
- `test_queries.py` — tree-sitter-style query patterns (fields, nested nodes,
  alternation, wildcards, quantifiers, `#eq?`/`#not-eq?`/`#match?`/
  `#not-match?`/`#any-of?` predicates), query error cases, ANSI/JSON
  highlighting, and symbol extraction on both built-in grammars.
- `test_incremental.py` — incremental edits through `ctreesitter reparse
  --verify` (each edited tree is compared node-for-node with a fresh parse),
  delete/insert/replace edits on JSON and C, node-reuse counters for local
  edits on large documents, deterministic edit fuzzing (five seeds, 25-40
  edits per run) and the in-process `bench` command.
- `helpers.py` — shared binary locator/runner and tree walkers.
- `fixtures/` — sample JSON and C inputs used by the tests.

The binary also runs its own compiled C+ unit suite: `apps/ctreesitter/bin/ctreesitter selftest`
(regex compiler, grammar validation, JSON/C parses, query predicates, 240
fuzz edits checked against fresh parses, targeted incremental cases).
