# csql-parser tests

End-to-end tests for the C+ `csql-parser` (SQL lexer, parser, AST and pretty-printer).
They build `apps/csql-parser/bin/csql-parser` if it is missing and use Python's
built-in `sqlite3` module as the conformance oracle. No network access.

```sh
python3 -m pytest tests/csql-parser -q              # pytest
python3 -m unittest discover -s tests/csql-parser   # unittest fallback
```

Coverage:

- `TestCli` — `--help`, `--version`, usage errors, stdin/`-`, file input, `--check`,
  multi-statement scripts.
- `TestLexer` — token kinds, string escapes, quoted identifiers (`"x"`, `` `x` ``,
  `[x]`), dollar-quoted strings, bind parameters, numeric forms, comments, positions.
- `TestAst` — AST shape for select cores, clauses, ordering/nulls, joins (`ON`/`USING`),
  subquery tables and aliases, CTEs (recursive, materialized), set operations, `VALUES`,
  window functions/frames/named windows, `FILTER`/`WITHIN GROUP`, `CASE`, `CAST`/`::`,
  `COLLATE`, `EXTRACT`, predicates (`IS`, `BETWEEN`, `IN`, `LIKE`, `EXISTS`), precedence,
  literals/identifiers, stars, INSERT/ON CONFLICT/RETURNING, UPDATE, DELETE, CREATE
  TABLE constraints/types, CREATE VIEW/INDEX, DROP, ALTER, PRAGMA, EXPLAIN, transactions,
  ATTACH/DETACH, TRUNCATE, and S-expression output.
- `TestGolden` — golden JSON AST and golden pretty output for the grammar fixtures in
  `fixtures/{queries,dml,ddl,windows,cte,expressions}.sql` (`golden/*.json`,
  `golden/*.pretty.sql`).
- `TestPrettyRoundTrip` — `--pretty` is idempotent and preserves the AST (modulo
  positions) for every fixture and every one of the 73 statements in the corpus.
- `TestSQLiteConformance` — the conformance oracle:
  - pretty-printing `fixtures/sqlite_setup.sql` and executing the result in SQLite
    produces the same tables, columns and rows as the original script;
  - the 73 statements in `fixtures/sqlite_corpus.txt` are accepted by the parser and
    executed sequentially through two identical SQLite databases (original vs
    pretty-printed); every statement must return identical rows (or identical
    `RETURNING` output);
  - window/CTE query results are compared row-for-row with SQLite;
  - SQLite prepares the pretty-printed form of the corpus statements.
- `TestNegative` — 34 invalid SQL fixtures in `fixtures/negative/` with exact
  `line`/`col`/message expectations in `fixtures/negative/expected.json`; 33 are also
  rejected by SQLite (the 34th is an unterminated block comment, which SQLite accepts
  as running to end of input — csql-parser reports it as an error). Plus inline syntax
  errors and lexer errors in `--tokens` mode.
- `TestStatsAndBench` — `--stats`, `--bench N` on the combined corpus, `--selftest`.
- `TestLibraryEmbed` — builds `apps/csql-parser/examples/embed.cp` with `c+` and runs
  it (success and error paths) to prove the library headers work outside the CLI.

Fixtures:

```
fixtures/queries.sql        SELECT / joins / grouping / ordering / set operations
fixtures/dml.sql            INSERT / ON CONFLICT / UPDATE / DELETE / RETURNING
fixtures/ddl.sql            CREATE TABLE / VIEW / INDEX / DROP / ALTER / PRAGMA / ...
fixtures/windows.sql        window functions, frames, named windows
fixtures/cte.sql            WITH, RECURSIVE, MATERIALIZED, CTE + DML
fixtures/expressions.sql    every expression form and operator
fixtures/sqlite_setup.sql   schema + seed data used by the SQLite conformance tests
fixtures/sqlite_corpus.txt  73 statements executed against SQLite as the oracle
fixtures/negative/*.sql     invalid statements + expected.json (line, col, message)
golden/                     golden JSON AST + pretty output per fixture
```

Regenerating goldens after an intentional AST/pretty change:

```sh
B=apps/csql-parser/bin/csql-parser
for f in tests/csql-parser/fixtures/{queries,dml,ddl,windows,cte,expressions}.sql; do
  n=$(basename "$f" .sql)
  "$B" --json "$f" > "tests/csql-parser/golden/$n.json"
  "$B" --pretty "$f" > "tests/csql-parser/golden/$n.pretty.sql"
done
```
