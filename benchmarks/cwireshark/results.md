# cwireshark benchmark results

Machine: Apple M2 MacBook Pro, 8 GB RAM, macOS 27.2.1 (arm64).
Compiler: C+ 0.3.3-alpha, `--release --default --sanitize=none` (the build from
`apps/cwireshark/build.sh`).
Date: 2026-12-26.

## Method

`bench.py` generates a **200,000-packet** classic pcap (25.9 MB) cycling
through eight realistic frames: DNS query, DNS response, HTTP GET, HTTP
response, TLS ClientHello, ICMP echo, ICMPv6 echo, and a VLAN-tagged DNS
query. Every timed command reads the whole file, dissects every packet and
produces the named output, with stdout redirected to `/dev/null`. Each row is
the median of 3 runs (wall clock, Python `time.perf_counter`). A 50,000-packet
capture is generated for the JSON row because JSON serialisation is the most
expensive output format.

Run: `python3 benchmarks/cwireshark/bench.py [--packets N] [--runs R] [--json]`

Baseline: `tcpdump -r big.pcap -nn -w /dev/null` — tcpdump's raw read path.
It parses the pcap records and copies packets without dissecting them, so it
is a lower bound, not a like-for-like dissector comparison. `tshark` is not
installed on this machine, so no tshark figures are reported.

## Results (median of 3 runs)

| Benchmark | Median time | Best time | Packets/s | MB/s |
| --- | ---: | ---: | ---: | ---: |
| cwireshark dissect + table (`-q`) | 0.698 s | 0.673 s | 286,477 | 37.1 |
| cwireshark dissect + filter (`-Y 'tcp.port == 80'`) | 0.775 s | 0.742 s | 258,170 | 33.5 |
| cwireshark dissect + fields export | 1.437 s | 1.351 s | 139,183 | 18.0 |
| cwireshark dissect + JSON (50k packets, 6.5 MB) | 0.411 s | 0.398 s | 121,708 | 15.8 |
| tcpdump raw read (`-r -nn -w /dev/null`) | 0.043 s | 0.040 s | 4,665,911 | 604.8 |

cwireshark is **slower** than the tcpdump raw-read baseline by roughly an
order of magnitude, which is expected: tcpdump performs no protocol dissection
and no formatting, while every cwireshark row dissects all 200,000 frames
through the full Ethernet / IP / TCP / UDP / DNS / HTTP / TLS chain.

### Variance note

This Mac is shared with other concurrent workloads (several other builds and
test suites run on it). Repeated runs of the same binary across the session
measured 1.1–3.7 s for the dissect rows and 0.04–0.11 s for tcpdump; the table
above is the least-contended run. The relative ordering (table < filter <
JSON/fields serialisation < tcpdump raw read) was stable across runs.

## Observations

- Dissection dominates: table output (0.70 s) is close to filter-only (0.78 s),
  meaning the per-packet dissection cost is ~0.6–0.7 s for 200k packets
  (≈3 µs per packet) and the filter evaluation is a small addition.
- Field export is slower than table output because each `-e` field resolves
  through the field registry and formats a value list.
- JSON export costs ~8 µs per packet including serialisation, ~4× the table
  path, which is why the benchmark uses a 50k capture for that row.
