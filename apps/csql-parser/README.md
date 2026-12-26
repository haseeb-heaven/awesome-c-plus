# csql-parser — SQL lexer, parser, AST and pretty-printer in C+

`csql-parser` lexes and parses SQL into a typed AST. It ships as an embeddable C+
library (`src/csql.hp`) and a CLI that dumps the AST as JSON or an S-expression,
prints the token stream, pretty-prints statements into canonical SQL, reports syntax
errors with `file:line:col`, and runs a built-in self test.

```
$ csql-parser --pretty -e 'select o.id, count(*) as n from orders o join items i on i.order_id = o.id
    where o.amount > 10 group by o.id having count(*) > 1 order by n desc limit 5'
SELECT o.id, count(*) AS n
FROM orders AS o
JOIN items AS i ON i.order_id = o.id
WHERE o.amount > 10
GROUP BY o.id
HAVING count(*) > 1
ORDER BY n DESC
LIMIT 5;
```

![csql-parser terminal session](../../docs/screenshots/csql-parser/session.png)

## What it does

| Stage | Details |
| --- | --- |
| Lexer | identifiers (with `$`), quoted identifiers `"x"` / `` `x` `` / `[x]` (doubled-delimiter escape), strings `'it''s'` and `$tag$…$tag$`, numbers (`42`, `0x1F`, `1.5e-3`, `.5`, `1_000`), bind parameters (`?`, `?1`, `:name`, `@name`, `$1`), `--` and `/* … */` comments, all operator forms (`<>`, `!=`, `<=`, `>=`, `\|\|`, `::`, `->`, `->>`, `<<`, `>>`, `:=`, …) |
| Queries | `SELECT [DISTINCT\|ALL]` result list with `AS` aliases (incl. quoted/string aliases), `FROM` with tables, subqueries, table functions, parenthesised joins and `AS` column aliases, joins (`JOIN`, `INNER`, `LEFT/RIGHT/FULL [OUTER]`, `CROSS`, `NATURAL […]`) with `ON` / `USING`, `WHERE`, `GROUP BY`, `HAVING`, `WINDOW w AS (…)`, `QUALIFY`, `ORDER BY expr [ASC\|DESC] [NULLS FIRST\|LAST]`, `LIMIT` / `OFFSET` (incl. SQLite `LIMIT off, n`), `UNION` / `INTERSECT` / `EXCEPT [ALL]`, `VALUES`, `WITH [RECURSIVE]` CTEs (column lists, `MATERIALIZED` / `NOT MATERIALIZED`), scalar/`IN`/`EXISTS` subqueries |
| Expressions | precedence-climbing parser: `OR`, `AND`, `NOT`, comparisons, `IS [NOT] NULL/TRUE/FALSE/UNKNOWN`, `IS [NOT] DISTINCT FROM`, `[NOT] IN`, `[NOT] BETWEEN [SYMMETRIC]`, `[NOT] LIKE/ILIKE/GLOB/REGEXP/MATCH … ESCAPE`, `EXISTS`, `CASE` (simple + searched), `CAST` / `TRY_CAST` / `::`, `COLLATE`, `EXTRACT(field FROM expr)`, bitwise `\| & << >>`, `+ - * / %`, `\|\|`, `->` / `->>`, unary `- + ~ NOT`, tuples `(a, b)`, function calls (`DISTINCT`, `count(*)`, named args `f(x := 1)`, aggregate `ORDER BY` inside the call, `FILTER (WHERE …)`, `WITHIN GROUP (ORDER BY …)`, `OVER name` / `OVER (PARTITION BY … ORDER BY … frame)`, frames `ROWS/RANGE/GROUPS` with `BETWEEN`, `UNBOUNDED PRECEDING/FOLLOWING`, `CURRENT ROW`, `n PRECEDING/FOLLOWING`, `EXCLUDE CURRENT ROW/GROUP/TIES/NO OTHERS`), `CURRENT_DATE/TIME/TIMESTAMP/USER…` |
| DML | `INSERT [OR REPLACE\|IGNORE\|ABORT\|FAIL\|ROLLBACK]` / `REPLACE` (column list, `VALUES` rows, `DEFAULT VALUES`, `SELECT`, `ON CONFLICT [(cols)] [WHERE] DO NOTHING` / `DO UPDATE SET … [WHERE]`, `RETURNING`), `UPDATE [OR …] t [AS a] SET a = …, (b, c) = (subquery) [FROM …] [WHERE] [RETURNING]`, `DELETE FROM t [USING …] [WHERE] [RETURNING]` |
| DDL | `CREATE [TEMP\|UNLOGGED] TABLE [IF NOT EXISTS]` with column constraints (`NOT NULL`, `NULL`, `PRIMARY KEY [AUTOINCREMENT]`, `UNIQUE`, `DEFAULT expr`, `CHECK (…)`, `REFERENCES t [(cols)] [ON DELETE/UPDATE action]`, `COLLATE`, `GENERATED ALWAYS AS (…) [STORED\|VIRTUAL]`, `AUTO_INCREMENT`, `UNSIGNED`), named constraints, table constraints (`PRIMARY KEY`, `UNIQUE`, `CHECK`, `FOREIGN KEY … REFERENCES`, `CONSTRAINT name …`), `CREATE [OR REPLACE] [TEMP] [MATERIALIZED] VIEW … AS`, `CREATE [UNIQUE] INDEX [IF NOT EXISTS] … (expr [ASC\|DESC], …) [WHERE …]`, `DROP TABLE/VIEW/INDEX/SCHEMA/SEQUENCE/MATERIALIZED VIEW [IF EXISTS] [CASCADE]`, `ALTER TABLE` (`ADD COLUMN [IF NOT EXISTS]`, `DROP COLUMN [IF EXISTS]`, `RENAME TO`, `RENAME COLUMN … TO`, `ALTER COLUMN SET/DROP DEFAULT`, `SET/DROP NOT NULL`, `TYPE`), `CREATE SCHEMA/SEQUENCE`, `TRUNCATE` |
| Other statements | `PRAGMA name[=value]`, `PRAGMA name(value)`, `EXPLAIN [ANALYZE] [QUERY PLAN] stmt`, `ATTACH [DATABASE] file AS name`, `DETACH [DATABASE] name`, `BEGIN [TRANSACTION]`, `COMMIT`/`END`, `ROLLBACK [TO [SAVEPOINT] name]`, `SAVEPOINT name`, `RELEASE [SAVEPOINT] name` |
| Types | multi-word types (`DOUBLE PRECISION`, `CHARACTER VARYING`, `UNSIGNED BIG INT`, `TIMESTAMP WITH/WITHOUT TIME ZONE`), type arguments (`VARCHAR(255)`, `DECIMAL(10, 2)`, `ENUM('a', 'b')`), `STRUCT(name TYPE, …)` / `UNION` / `MAP` fields, array suffixes (`INT[]`) |
| Emitters | JSON (stable key order), S-expression, canonical SQL pretty-printer, node statistics |
| Diagnostics | `file:line:col: SyntaxError: message` on stderr, exit code 1; usage/I-O errors exit 2 |

## Compatibility matrix (honest coverage)

Dialect target: SQLite 3 + DuckDB core, plus the PostgreSQL-style syntax those accept
(`::`, `ILIKE`, `FILTER`, `WITHIN GROUP`, `MATERIALIZED` CTEs, `IS DISTINCT FROM`,
`QUALIFY`, `TRY_CAST`). The parser has no dialect flag; it accepts the union of these
constructs.

| Area | Status | Notes |
| --- | --- | --- |
| SELECT / joins / grouping / ordering / limits | ✅ | verified against SQLite 3.55: 73-statement corpus parses, executes and the pretty-printed form returns **identical rows** (tested) |
| CTEs (incl. `WITH RECURSIVE`, CTE + INSERT/UPDATE/DELETE) | ✅ | tested against SQLite results |
| Window functions, frames, named windows, `FILTER`, `WITHIN GROUP` | ✅ | tested against SQLite results |
| INSERT / UPDATE / DELETE / RETURNING / ON CONFLICT | ✅ | tested against SQLite (incl. result rows and `RETURNING`) |
| DDL: CREATE TABLE/VIEW/INDEX/SCHEMA/SEQUENCE, DROP, ALTER, PRAGMA, transactions | ✅ | pretty-printed setup script recreates an identical database (tables, columns, rows; tested) |
| Expression precedence | ⚠️ SQLite order | `\|\|` binds tighter than `* / %` (SQLite); DuckDB/Postgres rank `\|\|` below comparison operators — expressions mixing `\|\|` with comparison/arithmetic can differ, add parentheses to be explicit |
| `LIMIT off, n` (SQLite) | ✅ | normalised to `LIMIT n OFFSET off` when printed |
| `ISNULL` / `NOTNULL` (SQLite postfix) | ✅ | normalised to `IS NULL` / `IS NOT NULL` |
| `[x]` bracket identifiers | ✅ | printed with standard double quotes |
| Not supported (gap) | ❌ | MySQL `ON DUPLICATE KEY UPDATE` (explicit error), `PIVOT`/`UNPIVOT`, `MERGE`, `FETCH FIRST n ROWS ONLY`, `SELECT … FOR UPDATE`, `SET`/`CALL` statements, Postgres `DISTINCT ON`, `INTERVAL '1 day'` literals (use `INTERVAL` as a function or cast a string), array literals / list indexing (`[1, 2]`, `arr[1]` — `[` always starts a quoted identifier), `{'a': 1}` map literals, `ARRAY[…]`, `SELECT * EXCLUDE/REPLACE`, `USING SAMPLE`, `AT TIME ZONE`, standard `SUBSTRING(x FROM 1 FOR 2)` / `TRIM(… FROM …)` / `POSITION(…)` / `OVERLAY(…)` forms (the ordinary function-call forms parse), `LATERAL`, `TABLESAMPLE` |
| Keyword handling | contextual | only structural words (`SELECT`, `FROM`, `WHERE`, `JOIN`, `GROUP`, …) are reserved; words such as `name`, `type`, `value`, `key`, `status`, `count` work as unquoted identifiers; reserved words need quoting (`"order"`) |
| Comments | `--` and `/* */` | block comments do not nest |
| Positions | node start | `line`/`col` of each node's first token; no end positions or byte offsets |
| Column-level type/constraint semantics | syntax only | the parser records types and constraints; it does not resolve them against a schema |

## Modern C+

The parser is Modern C+ in the default compiler mode (no `--legacy-c`), built on the
C+ SDK headers and the C standard library:

* **Arena** — every token, AST node and string copy lives in `SqlArena`, a class
  wrapping a `stdlib_arena` (`stdlib/arena.hp`). `arena_reset()` rewinds it between
  parses for `--bench`.
* **Slices** — identifiers, operators and literals are borrowed `Slice {ptr, len}`
  views; strings and case-folded keywords are copied into the arena.
* **Precedence climbing** — expressions use one Pratt loop over a precedence table;
  statements use plain recursive descent.
* **Output** — JSON, S-expressions and canonical SQL are assembled in an arena-backed
  `OutBuf`; the pretty-printer runs in a compact one-line mode for sub-expressions.
* **Lifetimes** — arenas are created in `main` and released at exit; the library API
  (`csql_try_parse`) is `setjmp`/`longjmp` guarded so an embedder receives `g_err`
  (`line`, `col`, `msg`) instead of an aborted process.

## Build

Toolchain: the C+ compiler `c+` (v0.3.3-alpha). The SDK is expected on `PATH` or at
`~/.capy/work/cplus-sdk/bin`.

```sh
# macOS / Linux
./build.sh              # -> bin/csql-parser and dist/csql-parser-macos-arm64
./build.sh --debug      # debug build
# Windows (PowerShell; uses the Windows host build of c+)
./build.ps1             # -> bin/csql-parser.exe
```

Only the C standard library (`stdio`, `stdlib`, `string`, `ctype`, `setjmp`, `time`)
is used, so the same sources build on each host C+ targets.

## Usage

```
csql-parser [options] [file.sql | -]
  --json      emit the AST as JSON (default)
  --sexp      emit the AST as an S-expression
  --tokens    print the token stream (line:col KIND text)
  --pretty    pretty-print the parsed statements in canonical SQL
  --stats     print token/node counts, tree depth and byte size
  --check     parse only: quiet on success, diagnostic on failure
  --bench N   parse the input N times in-process and print timings
  --selftest  run the built-in self tests
  -e CODE     parse CODE instead of a file
  -h --help   show this help
  --version   print the version
```

```sh
csql-parser query.sql                    # JSON AST on stdout
csql-parser --pretty query.sql           # canonical SQL
csql-parser --sexp query.sql             # (script (select (select-core ...)))
csql-parser --tokens query.sql           # token stream
cat schema.sql | csql-parser --check     # stdin; silent on success
csql-parser -e 'SELECT 1 + 2 * 3' --stats
csql-parser broken.sql                   # broken.sql:1:17: SyntaxError: ...
```

Several statements separated by `;` are accepted; a trailing `;` is optional.

Example JSON (one line per parse; keys ordered `type, line, col, …`):

```json
{"type":"Script","line":1,"col":1,"statements":[{"type":"Select","line":1,"col":1,
 "body":{"type":"SelectCore","line":1,"col":1,"results":[{"type":"Result","line":1,"col":8,
   "expr":{"type":"Ident","line":1,"col":8,"name":"a"}}],
  "from":[{"type":"Table","line":1,"col":15,"name":["t"],"alias":{"type":"Ident","line":1,"col":17,"name":"t"}}],
  "where":{"type":"Binary","line":1,"col":24,"op":">","left":{"type":"Ident","line":1,"col":22,"name":"a"},
   "right":{"type":"Number","line":1,"col":26,"value":"0"}}}}]}
```

## Library

`src/csql.hp` is the umbrella header. `csql_try_parse(src, len, line, col)` returns a
`Q_SCRIPT` node or `nullptr` with `g_err` set; `emit_json`, `emit_sexp`, `emit_pretty`
write into an `OutBuf`. See `examples/embed.cp`:

```sh
c+ build examples/embed.cp --release --default --no-werror --sanitize=none -I src -o bin/embed
./bin/embed 'SELECT id, name FROM users WHERE active = 1'
```

```
statements: 1
first statement: SELECT with 2 result column(s)
first table: users
has WHERE clause: yes
SELECT id, name
FROM users
WHERE active = 1;
```

## Tests

```sh
python3 -m pytest tests/csql-parser -q     # or: python3 -m unittest discover -s tests/csql-parser
```

59 tests in `tests/csql-parser/test_csql_parser.py`: CLI, lexer, AST shape for every
construct, golden JSON and golden pretty output for six SQL grammar fixtures,
pretty idempotence + AST stability for every fixture and every corpus statement,
**SQLite conformance** (73-statement corpus executed sequentially through Python's
`sqlite3`: original and pretty-printed statement must return identical rows; the
pretty-printed setup script must recreate an identical database), 34 negative
fixtures with exact line/column diagnostics (33 of them rejected by SQLite too), stats,
bench, selftest, and the embed example built from source. See
`tests/csql-parser/README.md`.

## Benchmark

Measured on this Apple Silicon MacBook Pro (macOS 27.2.1, arm64) with the C+ 0.3.3-alpha
release build on a deterministic 269,500-byte SQL corpus (1,120 statements, 65,241 AST
nodes, 77,561 tokens). Full method in
[`benchmarks/csql-parser/results.md`](../../benchmarks/csql-parser/results.md).

| Measurement | Median | Notes |
| --- | ---: | --- |
| csql-parser in-process lex + parse | **9.24 ms** (**27.8 MB/s**) | `--bench 25`, best of 3 |
| csql-parser `--check` (cold process) | 40.60 ms | parse + arena setup |
| csql-parser `--pretty` (cold process) | 42.89 ms | parse + canonical print |
| csql-parser `--json` (cold process) | 46.42 ms | parse + JSON emit |
| SQLite 3.55 prepare (`EXPLAIN`, in-process, Python `sqlite3`) | 146.74 ms | csql-parser is **15.9x faster** |

SQLite prepares and compiles every statement on an in-memory database; csql-parser
builds a reusable typed AST (and `--pretty`/`--json` serialise it on top). The
comparison is front-end overhead, not identical work.

## Layout

```
apps/csql-parser/
  src/csql_core.hp     slices, arena, output buffer, diagnostics
  src/csql_lexer.hp    tokens and SQL lexer
  src/csql_ast.hp      AST model, recursive-descent + precedence-climbing parser
  src/csql_print.hp    JSON, S-expression, pretty-printer, statistics
  src/csql.hp          umbrella header + parse API
  src/csql_parser.cp   CLI + built-in self tests
  examples/embed.cp    library embedding example
  build.sh build.ps1 run.sh
  dist/csql-parser-macos-arm64
```
