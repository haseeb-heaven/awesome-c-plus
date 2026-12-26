# cwireshark — a network packet analyzer in C+

`cwireshark` is a single-binary, Wireshark-style packet analyzer written in
Modern C+ with no third-party libraries: it reads classic **pcap** and
**pcapng** captures or captures **live traffic** (macOS `/dev/bpf*`, Linux
`AF_PACKET`), dissects Ethernet / VLAN / ARP / IPv4 / IPv6 / TCP / UDP / ICMP /
ICMPv6 / DNS / HTTP / TLS, applies a Wireshark-compatible **display-filter**
subset, and presents results as a packet list, protocol detail tree, hex
dump, JSON / CSV / field export, statistics reports, TCP stream follow, and
an interactive three-pane **TUI**.

![cwireshark TUI: packet list, detail tree and hex bytes](../../docs/screenshots/cwireshark/tui-main.png)

## Why C+

Packet dissection is a tight byte-in / struct-out loop where every offset is
an untrusted length field from the wire. C+ keeps C's direct control over the
packet buffer and headers while the compiler's default safe mode checks the
indexing and bounds arithmetic that a hand-written C dissector gets wrong, and
resource structs (`PcapReader`, `PcapWriter`, `Capture`) release file handles
and mmap-less buffers deterministically at scope exit. The filter engine is a
`class` (`Filter`) that owns its AST arena and exposes `compile()` / `matches()`.
Everything is compiled with `c+ --default` (no `--legacy-c`).

## Build and run

```sh
# macOS arm64 / Linux (needs the C+ compiler, c+ 0.3.3-alpha)
cd apps/cwireshark
./build.sh                 # -> bin/cwireshark and dist/cwireshark-macos-arm64
./bin/cwireshark --version # cwireshark 1.0.0
./bin/cwireshark --selftest
```

`build.sh` honours `$CPLUS`, accepts `--release` (default) or `--debug`, and
prints `bin/cwireshark` as its last line so `scripts/build-all.sh` can pick it
up. A prebuilt release binary is committed at
`dist/cwireshark-macos-arm64`.

**Windows:** not supported natively (live capture needs BPF / AF_PACKET and
the TUI needs termios); `build.ps1` explains this and exits non-zero. Use WSL2
and run `./build.sh` there.

**Linux:** the `AF_PACKET` capture path and `build.sh` are implemented but were
not exercised on this macOS machine (see the compatibility matrix).

### Live capture permissions

- **macOS**: `/dev/bpf*` is readable by `root` or members of the `access_bpf`
  group (the Wireshark ChmodBPF installer creates it). When permission is
  missing, cwireshark reports `permission denied opening /dev/bpf`.
- **Linux**: `AF_PACKET` needs `CAP_NET_RAW` (`sudo` or
  `setcap cap_net_raw+ep bin/cwireshark`).

No libpcap is required on either platform: cwireshark opens the BPF character
devices directly and decodes the `struct bpf_hdr` record framing itself.

## Usage examples

```sh
# packet list (the default), coloured when stdout is a terminal
cwireshark -r capture.pcap

# Wireshark-style display filters
cwireshark -r capture.pcap -Y 'http.host contains "example"' -T table
cwireshark -r capture.pcap -Y 'dns and not arp'
cwireshark -r capture.pcap -Y 'tcp.flags.syn == 1 and tcp.flags.ack == 1'
cwireshark -r capture.pcap -Y 'port 53 or port 443'
cwireshark -r capture.pcap -Y '!(arp or dns) and frame.len > 100'

# detail tree and hex dump for one frame, or for every matching frame
cwireshark -r capture.pcap -x 8
cwireshark -r capture.pcap --hex 8
cwireshark -r capture.pcap -Y http -T detail

# field and JSON export
cwireshark -r capture.pcap -T fields -e frame.number -e ip.src -e ip.dst -e protocol
cwireshark -r capture.pcap -T fields -E header=y -E separator=, -e frame.number -e tcp.port
cwireshark -r capture.pcap -T json -Y dns

# filter, follow, and statistics
cwireshark -r capture.pcap --streams
cwireshark -r capture.pcap --follow 0            # reassembled HTTP conversation
cwireshark -r capture.pcap --follow 0 --follow-format hex
cwireshark -r capture.pcap -z summary -z hierarchy -z conv -z endpoints -z io

# export only matching packets to a new pcap
cwireshark -r capture.pcap -Y 'tcp.port == 80' -w http-only.pcap

# live capture (stop after 200 packets or 10 seconds), then write a pcap
cwireshark -D                                    # list interfaces
cwireshark -i lo0 -c 200 -w live.pcap
cwireshark -i en0 -a 10 -Y 'tcp or dns'

# interactive TUI (file or live)
cwireshark -r capture.pcap --tui
cwireshark -r capture.pcap --tui 8               # start on frame 8
cwireshark -i lo0 --tui -c 500
```

Output formats (`-T`): `table` (default), `detail`, `hex`, `json`, `fields`
(`-e` repeatable, `-E separator=<char>`, `-E header=y|n`), `csv` (default
fields: frame number, epoch time, src, dst, protocol, length, info).

## Display filters

The filter language is a subset of Wireshark's display filter syntax:

| Form | Examples |
| --- | --- |
| Protocol test | `tcp`, `udp`, `ip`, `ipv6`, `arp`, `icmp`, `icmpv6`, `dns`, `http`, `tls`, `vlan`, `eth`, `data` |
| Host / port shorthand | `host 10.0.0.5`, `src host 10.0.0.5`, `dst host fe80::53`, `port 443`, `src port 53000`, `dst port 53` |
| Comparison | `tcp.port == 80`, `ip.ttl < 64`, `frame.len >= 100`, `http.response.code != 200`, `dns.qry.type == 28` |
| String `contains` | `http.host contains "example"`, `http.user_agent contains cwireshark`, `dns.qry.name contains example` |
| Boolean logic | `and`/`&&`, `or`/`||`, `not`/`!`, parentheses |
| Bare field test | `tcp.flags.syn` (true when non-zero), `http.host` (field present and non-empty) |

`cwireshark -L` prints all 100+ fields (frame, eth, vlan, arp, ip, ipv6, tcp,
udp, icmp, icmpv6, dns, http, tls, data, plus the `protocol`, `info`, `src`
and `dst` column fields). A malformed filter is rejected before any packet is
read with a message and exit code 2:

```text
cwireshark: invalid filter: unknown field at position 4
```

Semantics notes: `!=` on a multi-valued field (`ip.addr`, `tcp.port`,
`udp.port`) means *no* value equals the operand, matching Wireshark; `ip.addr`
and `tcp.port` are stored as two values (source and destination) and compare
with "any value" semantics for all other operators.

## Interactive TUI

![cwireshark TUI display filter](../../docs/screenshots/cwireshark/tui-filter.png)

Three Wireshark-style panes — packet list, dissection tree and hex bytes —
drawn with ANSI escapes and raw-mode `termios` (no curses dependency):

| Key | Action |
| --- | --- |
| `q`, `Ctrl-C` | quit (restores the terminal and alternate screen) |
| `j` / `↓`, `k` / `↑`, `Space`/`PgDn`, `b`/`PgUp`, `Home`, `End` | move in the focused pane |
| `Tab` / `Shift-Tab`, `1` `2` `3` | cycle focus: packet list → detail tree → bytes |
| `g` | go to frame number |
| `f` or `/` | enter a display filter (`Enter` applies, `Esc` cancels; invalid filters are reported inline) |
| `c` | clear the filter |
| `s` | statistics overlay (`1` summary, `2` hierarchy, `3` conversations, `4` endpoints, `5` IO, `n`/`p` cycle) |
| `F` | follow the selected packet's TCP stream (`t` toggles ASCII/hex) |
| `L` | list TCP streams |
| `?` / `h` | key reference |

Live TUI capture (`-i lo0 --tui`) keeps the packet list updating while keys
remain responsive; the header shows `(capturing)` / `(capture stopped)`.

![cwireshark statistics overlay](../../docs/screenshots/cwireshark/tui-stats.png)
![cwireshark follow TCP stream](../../docs/screenshots/cwireshark/tui-follow.png)

## Protocol coverage and compatibility matrix

Honest status of what is implemented and what is a gap:

| Area | Supported | Gaps / notes |
| --- | --- | --- |
| Capture files | Classic pcap read (both byte orders, µs and ns magic), pcapng read (SHB, IDB with `if_tsresol` and `if_tsoffset`, EPB, SPB, obsolete PB), classic pcap write (µs) | No pcapng writing; pcapng supports up to 16 interfaces and does not decode `if_name`/comments/name-resolution blocks |
| Live capture | macOS BPF (`/dev/bpfN`, immediate mode, optional promiscuous), Linux `AF_PACKET` with `PACKET_ADD_MEMBERSHIP` promiscuous | Linux path not exercised on this macOS host; no BPF capture filters (display filters apply after capture); no pcapng output from live capture; Windows unsupported |
| Link layers | Ethernet II, 802.1Q / QinQ (up to 2 VLAN tags), BSD loopback `DLT_NULL`/`DLT_LOOP`, raw IP | No 802.11/radiotap, PPP, Linux SLL, or other link types (reported as "Unsupported link type") |
| ARP | Request / reply, sender and target MAC/IPv4 | No RARP / inverse ARP |
| IPv4 | Header fields, options skipped correctly, fragmentation flags, header checksum validation | Non-first fragments are not reassembled; first fragments are decoded only to L4 |
| IPv6 | Base header, Hop-by-Hop / Routing / Destination / Fragment / AH extension headers, ICMPv6 | No IPv6 fragment reassembly; extension header details are not shown individually |
| TCP | Header, flags, MSS / window-scale / SACK-permitted / timestamps options | TCP checksum is not verified; no sequence analysis (retransmits, keepalive detection). Stream reassembly is done by follow-stream, not inside the packet dissector, so HTTP headers split across TCP segments are not joined in the packet tree |
| UDP | Header, length, payload | UDP checksum is not verified |
| ICMP / ICMPv6 | Echo request/reply, destination unreachable, time exceeded, NDP types named | ICMP embedded-header decoding is not attempted |
| DNS | Header, compressed names, question, A / AAAA / CNAME / NS / PTR answers, rcode; over UDP and TCP | No DNS-over-HTTPS; only the first 4 answer records are summarised; SRV/MX/TXT RDATA shown as type+length only |
| HTTP | HTTP/1.x request line, status line, Host, User-Agent, Server, Content-Type, Content-Length | HTTP/2 and HTTP/3 (QUIC) not dissected; chunked body framing not decoded |
| TLS | Record header, handshake type, ClientHello version/SNI/ALPN, ServerHello, Application Data, Change Cipher Spec, Alert level/description | No certificate parsing, no cipher-suite list, no TLS 1.3 key log / decryption, no "transport" of messages spanning records |
| Display filters | Protocol, `host`/`port` shorthands, comparisons, `contains`, boolean logic, parentheses, bare field tests | No arithmetic operators, no `in { }` sets, no `matches` regex, no `slice`/`[i]` indexing, no `frame.time_delta` |
| Statistics | Summary, protocol hierarchy, conversations (TCP/UDP), endpoints (Eth/IPv4/IPv6/TCP/UDP ports), per-second IO histogram | No per-protocol conversation breakdown beyond TCP/UDP; no expert info |
| Follow stream | TCP reassembly per direction with retransmission trimming, out-of-order pending list (16 segments), ASCII and hex views, stream list | Gaps (missing segments) are counted but rendered as concatenated data without a marker; TLS payloads are not decrypted |
| TUI | Packet list / detail / bytes panes, selection, pane focus, filter prompt, goto frame, statistics and follow overlays, live capture | No tree-node collapse, no mouse, no column resizing, no cell export |
| Platform | macOS arm64 (built and tested), Linux source path (`AF_PACKET`), Windows unsupported | Linux build is expected to work but is not verified in this repo snapshot |

## Tests

```sh
python3 -m unittest tests/cwireshark/test_cwireshark.py -v     # 84 end-to-end tests
./apps/cwireshark/bin/cwireshark --selftest                     # 19 in-process tests
```

The unittest suite (run through `scripts/test-all.sh cwireshark`) covers CLI
errors, golden dissection of a 33-packet mixed capture, filters (positive and
negative), pcap/pcapng/big-endian/nanosecond round-trips, ZIP-free stream
follow, statistics, loopback live capture with real UDP datagrams, and TUI
interaction through a pseudo-terminal. `--selftest` exercises the same code
paths in-process (pcap round-trip, big-endian pcap, pcapng, malformed input,
DNS / HTTP / TLS / ARP / ICMPv6 / VLAN / fragments / loopback dissectors,
checksum validation, 40+ filter expressions and 11 invalid filters, TCP
reassembly with out-of-order and retransmitted segments, DNS name compression,
JSON escaping). See [tests/cwireshark/README.md](../../tests/cwireshark/README.md).

## Benchmark

`python3 benchmarks/cwireshark/bench.py` generates a 200,000-packet mixed
capture (25.9 MB: ARP, DNS, HTTP, TLS, ICMP, ICMPv6, VLAN) and measures
end-to-end wall time for dissection plus each output path. Measured on this
Apple M2 MacBook Pro (8 GB, macOS 27.2.1, C+ 0.3.3-alpha `--release`):

| Benchmark | Median wall time | Throughput |
| --- | ---: | ---: |
| dissect + table (`-q`) | 0.698 s | 286,477 pkt/s · 37.1 MB/s |
| dissect + filter (`-Y 'tcp.port == 80'`) | 0.775 s | 258,170 pkt/s · 33.5 MB/s |
| dissect + fields export | 1.437 s | 139,183 pkt/s · 18.0 MB/s |
| dissect + JSON (50k capture) | 0.411 s | 121,708 pkt/s · 15.8 MB/s |
| `tcpdump -r big.pcap -nn -w /dev/null` (baseline, raw read only) | 0.043 s | 4,665,911 pkt/s · 604.8 MB/s |

`cwireshark` is slower than `tcpdump`'s raw read baseline, as expected: tcpdump
in that mode copies packets without dissecting them, while every cwireshark
number includes full Ethernet/IP/TCP/UDP/DNS/HTTP/TLS dissection and the output
formatting. The machine is shared with other work, so wall times vary between runs
(earlier runs on the same build measured 1.1–3.7 s for the first three rows); full numbers and methodology are in
[benchmarks/cwireshark/results.md](../../benchmarks/cwireshark/results.md).
`tshark` is not installed on this machine, so no tshark comparison is reported.

![cwireshark CLI packet list](../../docs/screenshots/cwireshark/cli-table.png)
![cwireshark CLI statistics](../../docs/screenshots/cwireshark/cli-stats.png)
![cwireshark selftest](../../docs/screenshots/cwireshark/cli-selftest.png)

## Source layout

| File | Contents |
| --- | --- |
| `src/cwireshark.cp` | CLI parser, output formats (table / detail / hex / JSON / fields / CSV), file loading, capture loop, `main()` |
| `src/common.hp` | growable `CWStr`, byte-order helpers, MAC / IPv4 / IPv6 formatting, hex dump, JSON escaping, link-type names |
| `src/pcap.hp` | `PcapReader` / `PcapWriter` resource structs, classic pcap and pcapng readers |
| `src/dissect.hp` | `Dissect` result struct, link / network / transport / application dissectors, packet detail tree builder |
| `src/filter.hp` | 100+ field registry (`field_get_list`), `Filter` class (tokenizer, recursive-descent parser, evaluator) |
| `src/store.hp` | `PacketList` resource struct owning packets and their dissection |
| `src/follow.hp` | TCP stream tracking and reassembly (`TcpStream`), follow-stream and stream-list renderers |
| `src/analyze.hp` | summary, protocol hierarchy, conversations, endpoints, IO statistics |
| `src/capture.hp` | live capture: macOS BPF devices, Linux `AF_PACKET`, interface listing |
| `src/tui.hp` | interactive three-pane TUI (raw mode, key decoding, overlays) |
| `src/selftest.hp` | synthetic frame builders and the 19 built-in tests (`--selftest`) |

The shared demo capture generator is `tests/cwireshark/pcapgen.py`; it builds
the same packets used by the tests, screenshots and benchmark.
