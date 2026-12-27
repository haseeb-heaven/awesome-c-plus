# cproto benchmark results

- Measured: 2026-12-27 on Darwin 27.2.0 (arm64)
- Toolchain: C+ v0.4.0-alpha release build (`apps/cproto/dist/cproto-macos-arm64`)
- Baseline: Python protobuf 7.36.2 (interpreter `/opt/homebrew/bin/python3.12`), protoc libprotoc 36.2
- Workload: 1000-person `tutorial.AddressBook` (JSON 309544 bytes, binary 126270 bytes); 30 iterations × 3 reps in-process
- Wire check: the C+ encoder and Python protobuf produced byte-identical binaries for the workload.

## Headline

| Project | Benchmark | Original (s) | C+ (s) | Verdict |
| --- | --- | ---: | ---: | --- |
| cproto | Encode + decode 1,000-person address book (30×) | 2.017 | 0.14823 | C+ faster 14x |

## Per-operation breakdown

Seconds per operation (median of 3 reps × 30 ops):

| Operation | Python protobuf 7.36.2 (s) | C+ (s) | Verdict |
| --- | ---: | ---: | --- |
| JSON → binary | 0.038231 | 0.0030097 | C+ faster 13x |
| binary → JSON | 0.028996 | 0.0019314 | C+ faster 15x |
| Round trip (encode + decode) | 0.067227 | 0.0049411 | C+ faster 14x |

## Method

- C+ side: `cproto bench --schema tests/cproto/fixtures/addressbook.proto --type tutorial.AddressBook --json <payload> --iters 30` measures proto3 JSON → message tree → wire bytes and wire bytes → message tree → proto3 JSON in-process (fresh arena per JSON parse).
- Baseline side: Python protobuf in-process `json_format.Parse(...).SerializeToString()` and `ParseFromString(...)` followed by `json_format.MessageToJson(...)` on the same payload.
- Only the JSON ↔ binary path is compared; both sides parse the schema once at start-up. Reproduce with `python3 benchmarks/cproto/bench.py --write`.

## Raw C+ bench output

```
bench: schema=tests/cproto/fixtures/addressbook.proto type=tutorial.AddressBook bytes=126270 iters=30 json_bytes=309544 json_out_bytes=302044
json_to_tree_ms: 2.4560
json_to_msg_us_per_op: 2643.1667
msg_to_json_us_per_op: 1321.4000
encode_us_per_op: 366.5333
decode_us_per_op: 610.0333
json_to_bin_us_per_op: 3009.7000
bin_to_json_us_per_op: 1931.4333
encode_ns_per_op: 366533.3
decode_ns_per_op: 610033.3
encode_mb_per_s: 328.54
decode_mb_per_s: 197.40
decoded_bytes_total: 3788100
```
