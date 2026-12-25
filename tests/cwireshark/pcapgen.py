"""Synthetic packet and capture-file builders for cwireshark tests.

Pure Python (standard library only): Ethernet / VLAN / ARP / IPv4 / IPv6 /
TCP / UDP / ICMP / ICMPv6 / DNS / HTTP / TLS frames, plus classic pcap and
pcapng writers.  Everything is deterministic so goldens are stable.
"""
from __future__ import annotations

import socket
import struct

MAC_A = bytes.fromhex("020000000001")
MAC_B = bytes.fromhex("020000000002")
MAC_BROADCAST = b"\xff" * 6

IP_CLIENT = socket.inet_aton("10.0.0.5")
IP_SERVER = socket.inet_aton("10.0.0.2")
IP_RESOLVER = socket.inet_aton("10.0.0.53")
IP_GATEWAY = socket.inet_aton("10.0.0.1")
IPV6_CLIENT = socket.inet_pton(socket.AF_INET6, "fe80::1")
IPV6_SERVER = socket.inet_pton(socket.AF_INET6, "fe80::2")


def checksum(data: bytes) -> int:
    if len(data) % 2:
        data += b"\x00"
    total = 0
    for i in range(0, len(data), 2):
        total += (data[i] << 8) | data[i + 1]
    while total >> 16:
        total = (total & 0xFFFF) + (total >> 16)
    return (~total) & 0xFFFF


def eth(dst: bytes = MAC_B, src: bytes = MAC_A, ethertype: int = 0x0800) -> bytes:
    return dst + src + struct.pack("!H", ethertype)


def vlan_header(vid: int, inner_ethertype: int = 0x0800, pcp: int = 0) -> bytes:
    return struct.pack("!HH", 0x8100, (pcp << 13) | (vid & 0x0FFF)) + struct.pack("!H", inner_ethertype)


def arp(op: int, sha: bytes, spa: bytes, tha: bytes, tpa: bytes) -> bytes:
    return struct.pack("!HHBBH", 1, 0x0800, 6, 4, op) + sha + spa + tha + tpa


def ipv4(src: bytes, dst: bytes, proto: int, payload: bytes, ttl: int = 64,
         ident: int = 0x1234, flags_frag: int = 0x4000, dscp: int = 0,
         bad_checksum: bool = False) -> bytes:
    total = 20 + len(payload)
    header = struct.pack("!BBHHHBBH4s4s", 0x45, dscp, total, ident, flags_frag, ttl, proto, 0, src, dst)
    csum = checksum(header)
    if bad_checksum:
        csum ^= 0xFFFF
    header = header[:10] + struct.pack("!H", csum) + header[12:]
    return header + payload


def ipv6(src: bytes, dst: bytes, next_header: int, payload: bytes, hlim: int = 64) -> bytes:
    return struct.pack("!IHBB", 0x60000000, len(payload), next_header, hlim) + src + dst + payload


def tcp(sport: int, dport: int, seq: int, ack: int, flags: int, window: int = 65535,
        payload: bytes = b"", options: bytes = b"") -> bytes:
    offset = (20 + len(options)) // 4
    header = struct.pack("!HHIIBBHHH", sport, dport, seq, ack, offset << 4, flags & 0xFF, window, 0, 0)
    return header + options + payload


def tcp_mss_option(mss: int = 1460, ws: int | None = None, sack_perm: bool = False) -> bytes:
    opts = struct.pack("!BBH", 2, 4, mss)
    if sack_perm:
        opts += b"\x04\x02"
    if ws is not None:
        opts += struct.pack("!BBB", 1, 3, 3) + bytes([ws])
    while len(opts) % 4:
        opts += b"\x00"
    return opts


def udp(sport: int, dport: int, payload: bytes) -> bytes:
    return struct.pack("!HHHH", sport, dport, 8 + len(payload), 0) + payload


def icmp_echo(ident: int, seq: int, payload: bytes = b"pingdata", reply: bool = False) -> bytes:
    return struct.pack("!BBHHH", 0 if reply else 8, 0, 0, ident, seq) + payload


def icmpv6_echo(ident: int, seq: int, payload: bytes = b"ping6", reply: bool = False) -> bytes:
    return struct.pack("!BBHHH", 129 if reply else 128, 0, 0, ident, seq) + payload


def dns_name(name: str) -> bytes:
    out = b""
    for label in name.strip(".").split("."):
        out += bytes([len(label)]) + label.encode()
    return out + b"\x00"


def dns_query(txid: int, name: str, qtype: int = 1) -> bytes:
    return struct.pack("!HHHHHH", txid, 0x0100, 1, 0, 0, 0) + dns_name(name) + struct.pack("!HH", qtype, 1)


def dns_response(txid: int, name: str, addr: str | None = None, rcode: int = 0,
                 cname: str | None = None, qtype: int = 1) -> bytes:
    flags = 0x8180 | rcode
    answers = b""
    count = 0
    if rcode == 0 and cname:
        target = dns_name(cname)
        answers += struct.pack("!HHHIH", 0xC00C, 5, 1, 30, len(target)) + target
        count += 1
    if rcode == 0 and addr is not None:
        if ":" in addr:
            rdata = socket.inet_pton(socket.AF_INET6, addr)
            atype = 28
        else:
            rdata = socket.inet_aton(addr)
            atype = 1
        answers += struct.pack("!HHHIH", 0xC00C, atype, 1, 60, len(rdata)) + rdata
        count += 1
    header = struct.pack("!HHHHHH", txid, flags, 1, count, 0, 0)
    return header + dns_name(name) + struct.pack("!HH", qtype, 1) + answers


def http_get(path: str = "/index.html", host: str = "example.com",
             ua: str = "cwireshark-demo/1.0") -> bytes:
    return (
        f"GET {path} HTTP/1.1\r\n"
        f"Host: {host}\r\n"
        f"User-Agent: {ua}\r\n"
        "Accept: text/html,*/*\r\n"
        "Connection: close\r\n\r\n"
    ).encode()


def http_response(body: bytes = b"<html><body><h1>Hello from cwireshark</h1></body></html>",
                  status: int = 200, reason: str = "OK",
                  ctype: str = "text/html; charset=utf-8") -> bytes:
    head = (
        f"HTTP/1.1 {status} {reason}\r\n"
        "Server: cwireshark-demo/1.0\r\n"
        f"Content-Type: {ctype}\r\n"
        f"Content-Length: {len(body)}\r\n"
        "Connection: close\r\n\r\n"
    ).encode()
    return head + body


def tls_client_hello(sni: str = "api.example.com", alpn: str = "h2",
                     version: int = 0x0303) -> bytes:
    rand = bytes(range(32))
    exts = b""
    if sni:
        name = sni.encode()
        entry = struct.pack("!BH", 0, len(name)) + name
        sni_list = struct.pack("!H", len(entry)) + entry
        exts += struct.pack("!HH", 0x0000, len(sni_list)) + sni_list
    if alpn:
        proto = alpn.encode()
        alpn_list = struct.pack("!H", 0) + struct.pack("!B", len(proto)) + proto
        alpn_list = struct.pack("!H", 1 + len(proto)) + struct.pack("!B", len(proto)) + proto
        exts += struct.pack("!HH", 0x0010, len(alpn_list)) + alpn_list
    exts += struct.pack("!HHH", 0x002B, 3, 0x0304)
    body = struct.pack("!H", version) + rand + b"\x00" + struct.pack("!HH", 2, 0x1301) + b"\x01\x00"
    body += struct.pack("!H", len(exts)) + exts
    hs = struct.pack("!B", 1) + len(body).to_bytes(3, "big") + body
    return struct.pack("!BHH", 22, 0x0301, len(hs)) + hs


def tls_server_hello(version: int = 0x0303) -> bytes:
    body = struct.pack("!H", version) + bytes(range(32, 64)) + b"\x00" + struct.pack("!HB", 0x1301, 0)
    hs = struct.pack("!B", 2) + len(body).to_bytes(3, "big") + body
    return struct.pack("!BHH", 22, 0x0303, len(hs)) + hs


def tls_application_data(payload: bytes = b"\x17\x03\x03\x00\x05hello") -> bytes:
    return struct.pack("!BHH", 23, 0x0303, len(payload)) + payload


def tls_alert(level: int = 2, desc: int = 40) -> bytes:
    return struct.pack("!BHH", 21, 0x0303, 2) + bytes([level, desc])


# ---------------- frame helpers (Ethernet link type) ----------------

def f_arp_request() -> bytes:
    return eth(MAC_BROADCAST, MAC_A, 0x0806) + arp(1, MAC_A, IP_CLIENT, b"\x00" * 6, IP_GATEWAY)


def f_arp_reply() -> bytes:
    return eth(MAC_A, MAC_B, 0x0806) + arp(2, MAC_B, IP_GATEWAY, MAC_A, IP_CLIENT)


def f_dns_query(txid: int = 0x1A2B, name: str = "example.com", qtype: int = 1,
                sport: int = 53000) -> bytes:
    payload = dns_query(txid, name, qtype)
    return eth() + ipv4(IP_CLIENT, IP_RESOLVER, 17, udp(sport, 53, payload))


def f_dns_response(txid: int = 0x1A2B, name: str = "example.com",
                   addr: str | None = "93.184.216.34", rcode: int = 0,
                   cname: str | None = None) -> bytes:
    payload = dns_response(txid, name, addr=addr, rcode=rcode, cname=cname)
    return eth(MAC_A, MAC_B, 0x0800) + ipv4(IP_RESOLVER, IP_CLIENT, 17, udp(53, 53000, payload))


def f_tcp(src: bytes, dst: bytes, sport: int, dport: int, seq: int, ack: int, flags: int,
          payload: bytes = b"", options: bytes = b"", window: int = 65535,
          src_mac: bytes = MAC_A, dst_mac: bytes = MAC_B) -> bytes:
    return eth(dst_mac, src_mac, 0x0800) + ipv4(src, dst, 6, tcp(sport, dport, seq, ack, flags, window, payload, options))


def f_udp(src: bytes, dst: bytes, sport: int, dport: int, payload: bytes) -> bytes:
    return eth() + ipv4(src, dst, 17, udp(sport, dport, payload))


def f_icmp_echo(seq: int = 1, reply: bool = False) -> bytes:
    if reply:
        return eth(MAC_A, MAC_B) + ipv4(IP_SERVER, IP_CLIENT, 1, icmp_echo(0x0001, seq, reply=True))
    return eth() + ipv4(IP_CLIENT, IP_SERVER, 1, icmp_echo(0x0001, seq))


def f_icmpv6_echo(seq: int = 1, reply: bool = False) -> bytes:
    if reply:
        return eth(MAC_A, MAC_B, 0x86DD) + ipv6(IPV6_SERVER, IPV6_CLIENT, 58, icmpv6_echo(0x4242, seq, reply=True))
    return eth(MAC_B, MAC_A, 0x86DD) + ipv6(IPV6_CLIENT, IPV6_SERVER, 58, icmpv6_echo(0x4242, seq))


def f_vlan_dns(vid: int = 100) -> bytes:
    payload = dns_query(0x7777, "vlan.example", 28)
    inner = ipv4(IP_CLIENT, IP_RESOLVER, 17, udp(53001, 53, payload))
    return MAC_B + MAC_A + vlan_header(vid) + inner


def f_http_stream() -> list[bytes]:
    """A complete TCP connection carrying one HTTP request and response."""
    cseq = 1000
    sseq = 5000
    frames = []
    frames.append(f_tcp(IP_CLIENT, IP_SERVER, 52344, 80, cseq, 0, 0x002, options=tcp_mss_option(1460, 7, True)))
    frames.append(f_tcp(IP_SERVER, IP_CLIENT, 80, 52344, sseq, cseq + 1, 0x012, options=tcp_mss_option(1460, 7),
                        src_mac=MAC_B, dst_mac=MAC_A))
    frames.append(f_tcp(IP_CLIENT, IP_SERVER, 52344, 80, cseq + 1, sseq + 1, 0x010))
    req = http_get("/index.html", "example.com")
    frames.append(f_tcp(IP_CLIENT, IP_SERVER, 52344, 80, cseq + 1, sseq + 1, 0x018, req))
    frames.append(f_tcp(IP_SERVER, IP_CLIENT, 80, 52344, sseq + 1, cseq + 1 + len(req), 0x010, src_mac=MAC_B, dst_mac=MAC_A))
    resp = http_response()
    head_len = resp.index(b"\r\n\r\n") + 4
    chunks = [resp[:head_len], resp[head_len:head_len + 20], resp[head_len + 20:]]
    off = 0
    for chunk in chunks:
        if not chunk:
            continue
        frames.append(f_tcp(IP_SERVER, IP_CLIENT, 80, 52344, sseq + 1 + off, cseq + 1 + len(req), 0x018, chunk,
                            src_mac=MAC_B, dst_mac=MAC_A))
        off += len(chunk)
    frames.append(f_tcp(IP_SERVER, IP_CLIENT, 80, 52344, sseq + 1 + len(resp), cseq + 1 + len(req), 0x011, src_mac=MAC_B, dst_mac=MAC_A))
    frames.append(f_tcp(IP_CLIENT, IP_SERVER, 52344, 80, cseq + 1 + len(req), sseq + 1 + len(resp), 0x010))
    return frames


def f_tls_stream() -> list[bytes]:
    """TCP connection with a TLS 1.2 handshake and application data."""
    cseq = 7000
    sseq = 9000
    frames = []
    frames.append(f_tcp(IP_CLIENT, IP_SERVER, 50123, 443, cseq, 0, 0x002, options=tcp_mss_option(1460, 7)))
    frames.append(f_tcp(IP_SERVER, IP_CLIENT, 443, 50123, sseq, cseq + 1, 0x012, options=tcp_mss_option(1460, 7),
                        src_mac=MAC_B, dst_mac=MAC_A))
    frames.append(f_tcp(IP_CLIENT, IP_SERVER, 50123, 443, cseq + 1, sseq + 1, 0x010))
    ch = tls_client_hello("api.example.com", "h2")
    frames.append(f_tcp(IP_CLIENT, IP_SERVER, 50123, 443, cseq + 1, sseq + 1, 0x018, ch))
    sh = tls_server_hello()
    frames.append(f_tcp(IP_SERVER, IP_CLIENT, 443, 50123, sseq + 1, cseq + 1 + len(ch), 0x018, sh, src_mac=MAC_B, dst_mac=MAC_A))
    app = tls_application_data(b"\x17\x03\x03\x00\x0bhello tls!!")
    frames.append(f_tcp(IP_SERVER, IP_CLIENT, 443, 50123, sseq + 1 + len(sh), cseq + 1 + len(ch), 0x018, app,
                        src_mac=MAC_B, dst_mac=MAC_A))
    return frames


def f_icmp_unreachable() -> bytes:
    inner = ipv4(IP_CLIENT, IP_SERVER, 17, udp(53000, 33434, b"trace"))[:28]
    payload = struct.pack("!BBHI", 3, 3, 0, 0) + inner
    return eth(MAC_A, MAC_B) + ipv4(IP_GATEWAY, IP_CLIENT, 1, payload)


def build_demo_capture() -> list[tuple[float, bytes]]:
    """A realistic mixed capture: ARP, DNS, HTTP, TLS, ICMP, ICMPv6, VLAN, UDP."""
    frames: list[bytes] = []
    frames.append(f_arp_request())
    frames.append(f_arp_reply())
    frames.append(f_dns_query(0x1A2B, "example.com", 1))
    frames.append(f_dns_response(0x1A2B, "example.com", "93.184.216.34"))
    frames.extend(f_http_stream())
    frames.append(f_icmp_echo(1))
    frames.append(f_icmp_echo(1, reply=True))
    frames.append(f_tls_stream().__getitem__(0))
    frames.extend(f_tls_stream()[1:])
    frames.append(f_dns_query(0x1A2C, "api.example.com", 1))
    frames.append(f_dns_response(0x1A2C, "api.example.com", "93.184.216.35"))
    frames.append(f_icmpv6_echo(1))
    frames.append(f_icmpv6_echo(1, reply=True))
    frames.append(f_vlan_dns(100))
    frames.append(f_udp(IP_CLIENT, IP_SERVER, 5353, 9999, b"hello udp payload"))
    frames.append(f_dns_query(0x1A2D, "missing.example.com", 1))
    frames.append(f_dns_response(0x1A2D, "missing.example.com", addr=None, rcode=3))
    frames.append(f_icmp_unreachable())
    # 1.0 ms spacing, starting at a fixed epoch
    base = 1_766_000_000.0
    return [(base + i * 0.0015, f) for i, f in enumerate(frames)]


def write_pcap(path: str, frames: list[tuple[float, bytes]] | list[bytes],
               linktype: int = 1, nano: bool = False, big_endian: bool = False) -> None:
    magic = 0xA1B23C4D if nano else 0xA1B2C3D4
    endian = ">" if big_endian else "<"
    with open(path, "wb") as f:
        f.write(struct.pack(endian + "IHHiIII", magic, 2, 4, 0, 0, 262144, linktype))
        for item in frames:
            if isinstance(item, tuple):
                ts, data = item
            else:
                ts, data = 0.0, item
            sec = int(ts)
            frac = int(round((ts - sec) * (1e9 if nano else 1e6)))
            if frac >= (10**9 if nano else 10**6):
                sec += 1
                frac = 0
            f.write(struct.pack(endian + "IIII", sec, frac, len(data), len(data)))
            f.write(data)


def _ng_block(block_type: int, body: bytes) -> bytes:
    pad = (-len(body)) % 4
    body = body + b"\x00" * pad
    total = 12 + len(body)
    return struct.pack("<II", block_type, total) + body + struct.pack("<I", total)


def write_pcapng(path: str, frames: list[tuple[float, bytes]] | list[bytes], linktype: int = 1) -> None:
    with open(path, "wb") as f:
        shb = struct.pack("<IHHq", 0x1A2B3C4D, 1, 0, -1)
        f.write(_ng_block(0x0A0D0D0A, shb))
        idb = struct.pack("<HHI", linktype, 0, 262144)
        f.write(_ng_block(1, idb))
        for item in frames:
            if isinstance(item, tuple):
                ts, data = item
            else:
                ts, data = 0.0, item
            ticks = int(round(ts * 1e9))
            body = struct.pack("<IIIII", 0, ticks >> 32, ticks & 0xFFFFFFFF, len(data), len(data)) + data
            f.write(_ng_block(6, body))


def build_large_capture(path: str, n: int = 200_000) -> None:
    """Write a large mixed capture for throughput benchmarks."""
    base_frames = [
        f_dns_query(0x1A2B, "example.com", 1),
        f_dns_response(0x1A2B, "example.com", "93.184.216.34"),
        f_tcp(IP_CLIENT, IP_SERVER, 52344, 80, 1000, 0, 0x018, http_get("/index.html", "example.com")),
        f_tcp(IP_SERVER, IP_CLIENT, 80, 52344, 5000, 1100, 0x018, http_response(), src_mac=MAC_B, dst_mac=MAC_A),
        f_tcp(IP_CLIENT, IP_SERVER, 50123, 443, 1, 0, 0x018, tls_client_hello("api.example.com", "h2")),
        f_icmp_echo(1),
        f_icmpv6_echo(1),
        f_vlan_dns(100),
    ]
    with open(path, "wb") as f:
        f.write(struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 262144, 1))
        sec = 1_766_000_000
        for i in range(n):
            data = base_frames[i % len(base_frames)]
            frac = (i * 1000) % 1_000_000
            f.write(struct.pack("<IIII", sec + i // 1000, frac, len(data), len(data)))
            f.write(data)


if __name__ == "__main__":
    import sys
    out = sys.argv[1] if len(sys.argv) > 1 else "demo.pcap"
    write_pcap(out, build_demo_capture())
    print(f"wrote {out} ({len(build_demo_capture())} packets)")
