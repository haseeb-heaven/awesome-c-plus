# uq tests

End-to-end tests for the C+ multi-format processor. They build `uq` if needed
and drive it as a subprocess with generated input files and stdin.

```sh
python3 -m unittest tests/uq/test_uq.py tests/uq/test_fidelity.py -v
# or
bash scripts/test-all.sh uq
```

`test_uq.py` (21 tests) covers the original converter/query surface:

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
- stdin (`-`), extension-based format inference, unicode escapes
- 15 malformed inputs across the four formats and usage errors

`test_fidelity.py` (17 tests) covers the kaumnen/uq-compatible behaviour:

- jq-style CLI shape, path expressions (`.a.b`, `.[0]`, `.[-1]`, `.[]`,
  `.[0:1]`, wildcards, `..`), pipes, `,`, `select`, `has`
- assignments `=`, `|=`, `+=`, parenthesised lvalues, `del(...)`, object/list
  constructors, `//`, `if/then/else`, interpolation, text/list/map builtins
- recursive merge `*` with `load("file")` and `*+` array concatenation
- YAML anchors/aliases/`<<` and multi-document files with `di`
- `-i` exact edits preserving spacing, comments and key order for YAML, JSONC,
  TOML and INI (the documentation examples)
- JSONC comments/trailing commas, CSV/TSV read + write, INI read + write
- `-o`, `-c`, `-r`, `-p`/`--from`, `--to`, `-n`
- exit codes: 1 for parse/expression/no-match errors, 3 for unsupported
  formats/flags
- legacy `convert` and `get` commands still work
