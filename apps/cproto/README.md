# cproto — Protocol Buffers compiler and runtime for C+

`cproto` is a Protocol Buffers (proto3 subset) toolkit written in Modern C+:
a `.proto` parser and schema inspector, a JSON descriptor generator, a
schema-driven wire-format encoder/decoder, a proto3 JSON ↔ binary translator,
a protoc-style text decoder, and a C+ code generator that emits a header and
source with `encode` / `decode` / field-accessor functions.

|  |  |
| --- | --- |
| **Language** | Modern C+ (C+ v0.4.0-alpha, default safe mode) |
| **Binary** | `apps/cproto/dist/cproto-macos-arm64` (release) |
| **Tests** | `tests/cproto/` — 55 tests, 85 subtests (pytest / unittest), protoc cross-check |
| **Benchmarks** | `benchmarks/cproto/` — measured against Python protobuf 7.36.2 |
| **Screenshots** | `docs/screenshots/cproto/` |

![cproto terminal session](../../docs/screenshots/cproto/session.png)

## What it does

- **Parse proto3 schemas** — messages, nested messages, enums, all scalar types
  (`double`, `float`, `int32/64`, `uint32/64`, `sint32/64`, `fixed32/64`,
  `sfixed32/64`, `bool`, `string`, `bytes`), `repeated`, `optional`, `oneof`,
  packed and unpacked repeated fields, `json_name`, `reserved`/`option`
  skipping, comments, package-qualified and relative type references, and
  `import` resolution (loaded relative to the importing file).
- **Generate descriptors** — `cproto descriptor` / `inspect --json` emits a
  structured JSON descriptor (syntax, package, imports, messages, nested types,
  enums, fields with json names, labels, packed flags, oneof membership, wire
  types).
- **Encode and decode the protobuf wire format** — base-128 varints, zigzag
  (`sint32`/`sint64`), fixed32/64, length-delimited strings/bytes/messages,
  packed repeated fields (decoder accepts packed *and* unpacked forms), and
  proto3 presence rules (implicit scalars omit defaults; `optional`, `oneof`
  and message fields carry explicit presence).
- **Translate between proto3 JSON and protobuf binary** — canonical JSON field
  names (lowerCamelCase) on output, original or camelCase names accepted on
  input, 64-bit integers as strings, bytes as base64, enums as names,
  `Infinity`/`-Infinity`/`NaN`, and strict duplicate/oneof/range errors.
- **Decode to protoc-style text format** — `cproto decode` prints the text
  format used by `protoc --decode`; `decode --json` prints canonical JSON.
- **Compile to C+** — `cproto compile schema.proto --out DIR` writes
  `<base>.pb.hp` and `<base>.pb.cp`: structs for every message/enum (including
  nested types, oneof unions, optional presence flags, repeated arrays, bytes),
  wire-size/encode/decode/free functions, and typed field accessors
  (`get_*`, `set_*`, `add_*`, `*_count`, `*_at`, `mutable_*`, `has_*`,
  `clear_*`).
- **Self-test and benchmark** — `cproto --selftest` (66 internal checks) and
  `cproto bench` (in-process JSON ↔ binary timings).

## Compatibility matrix (honest coverage)

Wire compatibility was verified against the official **protoc 36.2**
(`--encode` from textproto, `--decode`, `--decode_raw`) and **Python protobuf
7.36.2** (`json_format.Parse` / `MessageToJson`): for the `addressbook.proto`
and `kitchen.proto` fixtures (every scalar type, packed/unpacked repeated
fields, nested messages, enums with a negative value, oneof, optional,
imports), the binary produced by `cproto json-to-bin` is **byte-identical** to
protoc/Python protobuf, the text output is **identical** to `protoc --decode`,
and the JSON output is structurally identical to Python protobuf's.

| Area | Status | Notes |
| --- | --- | --- |
| proto3 schema parser | ✅ | messages, nested messages, enums, scalar types, `repeated`, `optional`, `oneof`, `packed`, `json_name`, `reserved`/`option` (ignored), comments |
| Imports | ✅ | resolved relative to the importing file, merged into one schema |
| Descriptor generation | ✅ | JSON descriptor (`descriptor`, `inspect --json`); not a binary `FileDescriptorSet` |
| Wire encoding/decoding | ✅ | varint, zigzag, fixed32/64, length-delimited, packed/unpacked, negative int32 10-byte varints, unknown fields skipped |
| JSON ↔ binary | ✅ | canonical proto3 JSON mapping (no maps / well-known-type special forms) |
| Text format decode | ✅ | byte-identical to `protoc --decode` on the fixtures |
| C+ code generation | ✅ | header + source with structs, accessors, `encoded_size`, `encode`, `decode`, `free`; compiled and run in the tests |
| Runs | ⚠️ | `uint32`-key/value maps are not implemented; `map<K,V>`, `group`, `extend`/`extensions`, `service`, proto2 syntax, and editions are rejected with a clear error |
| JSON special types | ❌ | `Any`, `Duration`, `Timestamp`, `FieldMask`, `Struct`/`Value` have no special JSON encoding; they are treated as ordinary messages |
| Unknown fields | ⚠️ | skipped on decode (not preserved or re-emitted); a known field with the wrong wire type is an error (protoc treats it as unknown) |
| Generated decoder merge | ⚠️ | a singular submessage appearing twice on the wire is **last-wins** in generated code (the schema-driven runtime merges, matching protobuf) |
| Enum aliases | ⚠️ | duplicate enum numbers are accepted without enforcing `allow_alias`; proto3 enums must have their first value equal to 0 (checked) |
| Descriptor binary (`--descriptor_set_out`) | ❌ | cproto emits a JSON descriptor only |
| Codegen JSON conversion | ❌ | generated code provides binary encode/decode + accessors only; use `cproto` for JSON |

## Usage

```
cproto <command> [options]

schema commands:
  compile <schema.proto> [--out DIR]        generate <base>.pb.hp + <base>.pb.cp
  descriptor <schema.proto> [--pretty]      JSON descriptor of the schema
  inspect <schema.proto> [--json] [--pretty] human summary (or descriptor JSON)

message commands (--schema FILE --type MESSAGE):
  encode --schema F --type T [-e JSON | --json FILE | FILE] [-o OUT]
  decode --schema F --type T [FILE] [-o OUT] [--json] [--pretty] [--preserve-proto-names]
  json-to-bin --schema F --type T [FILE] [-o OUT]
  bin-to-json --schema F --type T [FILE] [-o OUT] [--pretty] [--preserve-proto-names]

utilities:
  varint <n> | zigzag <n>                   encoding helpers
  bench --schema F --type T --json FILE [--iters N]
  --selftest | --version | --help
```

Exit codes: `0` ok, `1` schema/JSON/wire/I/O error, `2` usage error.

### Inspect a schema

```sh
cproto inspect tests/cproto/fixtures/addressbook.proto
```

```text
syntax: proto3
package: tutorial
messages: 3
  message tutorial.Person (9 fields, oneofs: contact)
    1  string name  [wire=2]
    ...
    5  string contact_email (json: contactEmail)  [oneof contact]  [wire=2]
    7  optional string nickname  [wire=2]
```

### JSON → binary → JSON

```sh
cproto json-to-bin --schema tests/cproto/fixtures/addressbook.proto \
    --type tutorial.AddressBook --json tests/cproto/fixtures/addressbook.json -o book.bin
cproto bin-to-json --schema tests/cproto/fixtures/addressbook.proto \
    --type AddressBook book.bin --pretty
cproto decode --schema tests/cproto/fixtures/addressbook.proto \
    --type AddressBook book.bin          # protoc-style text format
```

`encode` is an alias of `json-to-bin`; `decode --json` is equivalent to
`bin-to-json`. With no file (or `-`) input is read from stdin, so pipelines work:

```sh
echo '{"i32":150}' | cproto json-to-bin --schema mini.proto --type M | cproto decode --schema mini.proto --type M
```

### Compile to C+

```sh
cproto compile tests/cproto/fixtures/addressbook.proto --out build/gen
# build/gen/addressbook.pb.hp
# build/gen/addressbook.pb.cp
```

The generated header contains plain C-compatible structs and a small static
wire runtime; the source contains the implementations. Example of the generated
API:

```c
#include "addressbook.pb.hp"

AddressBook book;
memset(&book, 0, sizeof(book));
address_book_set_title(&book, "Friends");
Person *p = address_book_add_people(&book);
person_set_name(p, "Alice");
person_set_id(p, 123);
Person_PhoneNumber *ph = person_add_phones(p);
person_phone_number_set_number(ph, "555-0100");
person_phone_number_set_type(ph, PERSON_PHONE_TYPE_PHONE_TYPE_MOBILE);
person_set_nickname(p, "");              /* optional presence */
person_set_contact_phone(p, 15550001111LL); /* oneof contact */

size_t need = address_book_encoded_size(&book);
uint8_t buf[1024];
size_t n = address_book_encode(&book, buf, sizeof(buf));   /* 0 if cap too small */

AddressBook out;
int rc = address_book_decode(&out, buf, n);                /* 0 ok, -1 malformed */

address_book_free(&book);
address_book_free(&out);
```

Generated code is C+ (and C11) compatible; the tests compile it with
`c+ --default --no-werror --sanitize=none`, exercise the accessors, and verify
that the generated encoder emits the same bytes as the schema-driven runtime
and `protoc`.

### Self test

```sh
cproto --selftest
# selftest: 66 passed, 0 failed
```

## Build

macOS (arm64) and Linux (x86_64 / aarch64):

```sh
export PATH="$HOME/.capy/work/cplus-sdk-0.4.0/bin:$PATH"
bash apps/cproto/build.sh          # release -> bin/cproto + dist/cproto-<os>-<arch>
bash apps/cproto/build.sh --debug  # debug build
```

Or run straight from the source tree with `bash apps/cproto/run.sh <args>`.
`build.sh` honors `CPLUS=/path/to/c+` and falls back to a `c+` on `PATH`.

**Windows:** `apps/cproto/build.ps1` builds with the C+ Windows SDK when
`c+` is on `PATH`; otherwise it prints an explicit error. WSL2 with the Linux
toolchain is the verified path.

## Tests

```sh
python3 -m pytest tests/cproto -q
python3 -m unittest discover -s tests/cproto -t tests/cproto -p 'test_*.py'
```

See [tests/cproto/README.md](../../tests/cproto/README.md) for coverage. The
suite builds the binary if missing, compiles generated C+ with the C+ compiler
(when available), and cross-checks against `protoc` (and Python protobuf when
present); both external checks skip cleanly when the tools are absent.

## Benchmark

Measured on this Apple Silicon MacBook Pro (arm64, macOS); full method and raw
output in [benchmarks/cproto/results.md](../../benchmarks/cproto/results.md).
Workload: a 1,000-person `tutorial.AddressBook` (309,544-byte proto3 JSON,
126,270-byte binary), 30 iterations × 3 reps in-process. Baseline: Python
protobuf 7.36.2 (`protoc` 36.2 generated module). Wire bytes from both
encoders are identical.

| Project | Benchmark | Original (s) | C+ (s) | Verdict |
| --- | --- | ---: | ---: | --- |
| cproto | Encode + decode 1,000-person address book (30×) | 2.017 | 0.14823 | C+ faster 14x |

Per-operation breakdown (seconds/op): JSON → binary 0.03768 vs 0.0032552
(C+ faster 12x), binary → JSON 0.027342 vs 0.0018357 (C+ faster 15x).

## Modern C+

The implementation is Modern C+ in the default safe mode (no `--legacy-c`,
no external libraries):

- **Arena allocator** (`PbArena`) — bump allocation of schema nodes, tokens,
  and dynamic values; reset between parses for `benching`.
- **Bounded buffers** (`Buf`) — explicit growth with checked allocation.
- **Structured model** — `PbSchema`/`PbMessage`/`PbField`/`PbEnum` for schemas,
  `PVal`/`PFieldSlot` for message trees, a recursive-descent `.proto` parser,
  a hand-written JSON parser with UTF-8 and surrogate handling, and a
  code-emitting code generator.
- **No stubs** — every CLI command, the wire codec, the JSON translator, the
  text emitter and the C+ generator are implemented and tested end-to-end.

## Layout

```
apps/cproto/
  src/cproto_core.hp     arena, buffers, diagnostics, file I/O
  src/proto_schema.hp    proto3 lexer/parser, schema model, resolver, descriptor JSON
  src/proto_wire.hp      dynamic values, varint/zigzag/fixed, encode/decode
  src/proto_json.hp      JSON parser, proto3 JSON ↔ PVal, protoc text format
  src/proto_codegen.hp   C+ header/source generator
  src/cproto.cp          CLI driver, imports loader, self tests, bench
  build.sh / build.ps1 / run.sh
  dist/cproto-macos-arm64
tests/cproto/            pytest suite + fixtures + invalid schemas
benchmarks/cproto/       bench.py + measured results.md
docs/screenshots/cproto/ session.png
```

## Gaps

Known limitations are listed in the compatibility matrix above: no maps,
groups, extensions, services, proto2/editions, well-known-type special JSON,
unknown-field preservation, binary `FileDescriptorSet`, or JSON helpers in
generated code. Wire compatibility with the official protobuf toolchain is
verified for the supported proto3 subset.
