# cprometheus tests

Python `unittest` end-to-end tests for the cprometheus binary. Zero external
dependencies and zero network access (all target exporters bind `127.0.0.1`
on ephemeral ports).

```sh
python3 -m unittest tests/cprometheus/test_cprometheus.py -v
# or via the repository runner
scripts/test-all.sh cprometheus
```

The suite builds `apps/cprometheus/bin/cprometheus` via `build.sh` when the
binary is missing. 39 tests:

- **CLI** — `--version`, `--help` command/route listing, `--selftest`
  (87/87 in-binary checks), missing arguments, unknown commands.
- **Exposition parser** — text and JSON output, stdin, escapes, `NaN`/`±Inf`,
  scientific notation, timestamps, empty label sets; 14 negative inputs
  (bad value, duplicate label, unterminated label set/quote, invalid metric
  name, trailing tokens, bad timestamp, missing value, unknown/duplicate TYPE,
  bad escape, unquoted value, >12 labels) with line-numbered errors.
- **Scrape client** — text/JSON output, custom path, HTTP 503, connection
  refused, timeout (`--timeout 200ms` against a 1.5 s endpoint), malformed
  body, HTTPS rejection, invalid timeout flag.
- **End-to-end serve** — scrape → TSDB → `/api/v1/query`; matchers (`=`,
  `!=`, `=~`, `__name__`); `sum`/`avg`/`count`/`min`/`max` with `by`;
  `rate`/`increase`/`sum(rate(...))`; scalar arithmetic; `query_range`
  matrix; `/api/v1/series`, labels, label values, targets, status,
  buildinfo; `/metrics` round-trips through the binary's own parser;
  UI HTML; POST queries; CLI `query`/`targets`; config file with global
  interval and static labels.
- **Negative API cases** — missing/parse-error queries, unknown function,
  invalid regex, bad `time`, missing `match[]`, missing range parameters,
  reversed range, >500 points, zero step, 404, 405.
- **Failure modes** — down target reports `up 0` and `health: down` with
  `lastError`; malformed target body; slow target timing out; retention
  dropping old samples; invalid config files exit with status 2.
