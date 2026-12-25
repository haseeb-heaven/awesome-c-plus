# uq tests

End-to-end tests for the C+ multi-format converter. They build `uq` if needed
and drive it as a subprocess with generated input files and stdin.

```sh
python3 -m unittest tests/uq/test_uq.py -v
```

Coverage (21 tests):

- `--version` / `--help`
- JSON → YAML, JSON → TOML, JSON → XML exact content assertions
- TOML → JSON: tables, nested tables, array of tables, inline tables, literal
  strings, dotted keys, multi-line arrays, booleans, floats
- YAML → JSON: nested maps/lists, `- key: value` items, flow collections,
  quoting, comments, `---` marker, null scalars
- XML → JSON: attributes as `@attr`, repeated tags as arrays, CDATA, entities,
  self-closing elements, nested children
- round trips: JSON → YAML → JSON and JSON → TOML → JSON are exactly equal;
  JSON → XML → JSON preserves structure with stringified scalars; XML → XML is
  stable
- YAML writer quotes strings that look like numbers/booleans or contain `:`/`#`
- `get` queries in all four formats, `--raw`, `--compact`, and error cases
  (missing key, index out of range, indexing a non-array)
- stdin (`-`) input, extension-based format inference, unknown extension error
- JSON escapes and `\uXXXX` surrogate pairs
- 15 malformed inputs across all four formats, each asserting a non-zero exit
  and a `parse error` message mentioning the expected problem
- usage errors: missing `--to`, unknown format, unknown command, missing file
