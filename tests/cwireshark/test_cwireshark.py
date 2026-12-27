"""End-to-end tests for cwireshark (unittest; zero external dependencies).

Run from the repository root:
    python3 -m unittest tests/cwireshark/test_cwireshark.py -v
"""
from __future__ import annotations

import fcntl
import json
import os
import pty
import select
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import termios
import time
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
APP = os.path.join(ROOT, "apps", "cwireshark")
BIN = os.path.join(APP, "bin", "cwireshark")
DIST = os.path.join(APP, "dist", "cwireshark-macos-arm64")

sys.path.insert(0, HERE)
import pcapgen  # noqa: E402


def ensure_built() -> str:
    if not os.path.exists(BIN):
        subprocess.run([os.path.join(APP, "build.sh")], check=True, cwd=APP,
                       stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT)
    return BIN


def run(args, timeout=30, **kw):
    return subprocess.run([BIN] + args, capture_output=True, text=True, timeout=timeout, **kw)


def read_pcap(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:4] in (b"\xd4\xc3\xb2\xa1", b"\xa1\xb2\xc3\xd4", b"\x4d\x3c\xb2\xa1"), data[:4]
    magic = struct.unpack("<I", data[:4])[0]
    nano = magic == 0x4D3CB2A1
    linktype = struct.unpack("<I", data[20:24])[0]
    out = []
    off = 24
    while off + 16 <= len(data):
        sec, frac, caplen, origlen = struct.unpack("<IIII", data[off:off + 16])
        off += 16
        payload = data[off:off + caplen]
        off += caplen
        out.append((sec + (frac / (1e9 if nano else 1e6)), payload))
    return linktype, out


class CwTestCase(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        ensure_built()
        cls.tmp = tempfile.mkdtemp(prefix="cwireshark-test-")
        cls.demo_pcap = os.path.join(cls.tmp, "demo.pcap")
        pcapgen.write_pcap(cls.demo_pcap, pcapgen.build_demo_capture())
        cls.demo_frames = pcapgen.build_demo_capture()
        cls.npackets = len(cls.demo_frames)
        rc = run(["-r", cls.demo_pcap, "-T", "json"])
        assert rc.returncode == 0, rc.stderr
        cls.demo_json = json.loads(rc.stdout)

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def pkt(self, number):
        return self.demo_json[number - 1]

    def find(self, predicate):
        for p in self.demo_json:
            if predicate(p):
                return p
        self.fail("no packet matched predicate")


class TestCLIBasics(CwTestCase):
    def test_help(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for word in ("Usage:", "-r <file>", "-i <iface>", "--tui", "-Y <expr>", "-z <module>", "--selftest"):
            self.assertIn(word, r.stdout)

    def test_version(self):
        r = run(["--version"])
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "cwireshark 1.0.0")

    def test_selftest(self):
        r = run(["--selftest"])
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("0 failed", r.stdout)
        for name in ("pcap_roundtrip", "dissect_dns", "dissect_http", "dissect_tls", "filter_expressions",
                     "tcp_reassembly", "pcap_errors"):
            self.assertIn("ok   " + name, r.stdout)

    def test_list_fields(self):
        r = run(["-L"])
        self.assertEqual(r.returncode, 0)
        for field in ("frame.number", "ip.src", "tcp.port", "http.host", "dns.qry.name", "tls.handshake.extensions_server_name"):
            self.assertIn(field, r.stdout)

    def test_no_arguments_is_usage_error(self):
        r = run([])
        self.assertEqual(r.returncode, 2)
        self.assertIn("nothing to do", r.stderr)

    def test_unknown_option(self):
        r = run(["--definitely-not-an-option"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown option", r.stderr)

    def test_missing_file(self):
        r = run(["-r", os.path.join(self.tmp, "does-not-exist.pcap")])
        self.assertEqual(r.returncode, 1)
        self.assertIn("cannot open", r.stderr)

    def test_bad_file_magic(self):
        bad = os.path.join(self.tmp, "garbage.pcap")
        with open(bad, "wb") as f:
            f.write(b"this is definitely not a capture file")
        r = run(["-r", bad])
        self.assertEqual(r.returncode, 1)
        self.assertIn("not a pcap or pcapng file", r.stderr)

    def test_truncated_pcap(self):
        bad = os.path.join(self.tmp, "truncated.pcap")
        data = open(self.demo_pcap, "rb").read()
        with open(bad, "wb") as f:
            f.write(data[:24 + 30])
        r = run(["-r", bad])
        self.assertEqual(r.returncode, 1)
        self.assertIn("truncated", r.stderr)

    def test_invalid_filter_exit_code(self):
        r = run(["-r", self.demo_pcap, "-Y", "tcp.port =="])
        self.assertEqual(r.returncode, 2)
        self.assertIn("invalid filter", r.stderr)

    def test_unknown_field_in_filter(self):
        r = run(["-r", self.demo_pcap, "-Y", "no.such.field == 1"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("invalid filter", r.stderr)

    def test_unknown_output_format(self):
        r = run(["-r", self.demo_pcap, "-T", "yaml"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown output format", r.stderr)

    def test_fields_without_e(self):
        r = run(["-r", self.demo_pcap, "-T", "fields"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("requires at least one -e", r.stderr)

    def test_unknown_e_field(self):
        r = run(["-r", self.demo_pcap, "-T", "fields", "-e", "bogus.field"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown field", r.stderr)

    def test_frame_out_of_range(self):
        r = run(["-r", self.demo_pcap, "-x", "99999"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("does not exist", r.stderr)

    def test_write_to_bad_path(self):
        r = run(["-r", self.demo_pcap, "-w", "/nonexistent-dir-xyz/out.pcap"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("cannot create", r.stderr)


class TestGoldenDissection(CwTestCase):
    def test_packet_count(self):
        self.assertEqual(len(self.demo_json), self.npackets)
        self.assertEqual(len({p["frame"]["number"] for p in self.demo_json}), self.npackets)

    def test_arp_request_golden(self):
        p = self.pkt(1)
        self.assertEqual(p["protocol"], "ARP")
        self.assertEqual(p["arp"]["opcode"], 1)
        self.assertEqual(p["arp"]["src_ip"], "10.0.0.5")
        self.assertEqual(p["arp"]["dst_ip"], "10.0.0.1")
        self.assertEqual(p["arp"]["src_mac"], "02:00:00:00:00:01")
        self.assertEqual(p["info"], "Who has 10.0.0.1? Tell 10.0.0.5")
        self.assertEqual(p["src"], "10.0.0.5")
        self.assertEqual(p["dst"], "10.0.0.1")

    def test_arp_reply_golden(self):
        p = self.pkt(2)
        self.assertEqual(p["arp"]["opcode"], 2)
        self.assertEqual(p["info"], "10.0.0.1 is at 02:00:00:00:00:02")
        self.assertEqual(p["dst"], "10.0.0.5")

    def test_dns_query_golden(self):
        p = self.pkt(3)
        self.assertEqual(p["protocol"], "DNS")
        self.assertEqual(p["dns"]["id"], 0x1A2B)
        self.assertFalse(p["dns"]["response"])
        self.assertEqual(p["dns"]["qname"], "example.com")
        self.assertEqual(p["dns"]["qtype"], 1)
        self.assertEqual(p["udp"]["src_port"], 53000)
        self.assertEqual(p["udp"]["dst_port"], 53)
        self.assertEqual(p["ip"]["src"], "10.0.0.5")
        self.assertEqual(p["ip"]["dst"], "10.0.0.53")
        self.assertEqual(p["ip"]["ttl"], 64)
        self.assertEqual(p["ip"]["checksum_status"], 1)
        self.assertEqual(p["info"], "Standard query 0x1a2b A example.com")

    def test_dns_response_golden(self):
        p = self.pkt(4)
        self.assertTrue(p["dns"]["response"])
        self.assertEqual(p["dns"]["answers"], ["A 93.184.216.34 (ttl 60)"])
        self.assertEqual(p["info"], "Standard query response 0x1a2b A example.com -> A 93.184.216.34 (ttl 60)")

    def test_dns_nxdomain(self):
        p = self.find(lambda q: q.get("dns", {}).get("rcode") == 3)
        self.assertTrue(p["dns"]["response"])
        self.assertIn("NXDomain", p["info"])

    def test_http_request_golden(self):
        p = self.find(lambda q: q.get("http", {}).get("request") is True)
        self.assertEqual(p["protocol"], "HTTP")
        self.assertEqual(p["http"]["method"], "GET")
        self.assertEqual(p["http"]["uri"], "/index.html")
        self.assertEqual(p["http"]["host"], "example.com")
        self.assertEqual(p["http"]["user_agent"], "cwireshark-demo/1.0")
        self.assertEqual(p["tcp"]["src_port"], 52344)
        self.assertEqual(p["tcp"]["dst_port"], 80)
        self.assertEqual(p["info"], "GET /index.html HTTP/1.1")
        self.assertTrue(p["tcp"]["psh"])
        self.assertTrue(p["tcp"]["ack_flag"])

    def test_http_response_golden(self):
        p = self.find(lambda q: q.get("http", {}).get("request") is False)
        self.assertEqual(p["http"]["status"], 200)
        self.assertEqual(p["http"]["phrase"], "OK")
        self.assertEqual(p["http"]["server"], "cwireshark-demo/1.0")
        self.assertEqual(p["info"], "HTTP/1.1 200 OK")
        self.assertEqual(p["http"]["content_type"], "text/html; charset=utf-8")
        body = pcapgen.http_response()
        self.assertEqual(p["http"]["content_length"], len(body) - body.index(b"\r\n\r\n") - 4)

    def test_tcp_syn_has_mss(self):
        p = self.find(lambda q: q.get("tcp", {}).get("syn") and q["tcp"]["src_port"] == 52344)
        self.assertEqual(p["tcp"]["mss"], 1460)
        self.assertEqual(p["tcp"]["window_scale"], 7)
        self.assertIn("[SYN]", p["info"])

    def test_tcp_syn_ack_flags(self):
        p = self.find(lambda q: q.get("tcp", {}).get("syn") and q.get("tcp", {}).get("dst_port") == 52344)
        self.assertTrue(p["tcp"]["ack_flag"])
        self.assertIn("[SYN, ACK]", p["info"])
        self.assertEqual(p["tcp"]["src_port"], 80)

    def test_tls_client_hello_golden(self):
        p = self.find(lambda q: q.get("tls", {}).get("handshake_type") == 1)
        self.assertEqual(p["protocol"], "TLS")
        self.assertEqual(p["tls"]["sni"], "api.example.com")
        self.assertEqual(p["tls"]["alpn"], "h2")
        self.assertEqual(p["tls"]["content_type"], 22)
        self.assertEqual(p["tls"]["version"], 0x0301)
        self.assertEqual(p["info"], "Client Hello (SNI=api.example.com)")

    def test_tls_server_hello_and_app_data(self):
        sh = self.find(lambda q: q.get("tls", {}).get("handshake_type") == 2)
        self.assertEqual(sh["info"], "Server Hello")
        app = self.find(lambda q: q.get("tls", {}).get("content_type") == 23)
        self.assertEqual(app["info"], "Application Data")

    def test_icmp_echo_golden(self):
        req = self.find(lambda q: q.get("icmp", {}).get("type") == 8)
        self.assertEqual(req["protocol"], "ICMP")
        self.assertEqual(req["icmp"]["ident"], 1)
        self.assertEqual(req["icmp"]["seq"], 1)
        self.assertIn("Echo (ping) request", req["info"])
        rep = self.find(lambda q: q.get("icmp", {}).get("type") == 0)
        self.assertIn("Echo (ping) reply", rep["info"])
        self.assertEqual(rep["ip"]["src"], "10.0.0.2")

    def test_icmpv6_echo_golden(self):
        req = self.find(lambda q: q.get("icmpv6", {}).get("type") == 128)
        self.assertEqual(req["protocol"], "ICMPv6")
        self.assertEqual(req["icmpv6"]["seq"], 1)
        self.assertEqual(req["ipv6"]["src"], "fe80::1")
        self.assertEqual(req["ipv6"]["dst"], "fe80::2")
        self.assertEqual(req["info"], "Echo (ping) request  id=0x4242, seq=1, hlim=64")
        rep = self.find(lambda q: q.get("icmpv6", {}).get("type") == 129)
        self.assertIn("reply", rep["info"])

    def test_vlan_golden(self):
        p = self.find(lambda q: "vlan" in q)
        self.assertEqual(p["vlan"]["id"], 100)
        self.assertEqual(p["dns"]["qname"], "vlan.example")
        self.assertEqual(p["dns"]["qtype"], 28)
        self.assertEqual(p["eth"]["type"], "0x0800")

    def test_icmp_unreachable(self):
        p = self.find(lambda q: q.get("icmp", {}).get("type") == 3)
        self.assertEqual(p["icmp"]["code"], 3)
        self.assertIn("Port unreachable", p["info"])

    def test_protocols_chain_present(self):
        p = self.find(lambda q: q.get("http") and q["http"]["request"])
        self.assertEqual(p["frame"]["protocols"], ["eth", "ethertype", "ip", "tcp", "http"])
        dnsq = self.pkt(3)
        self.assertEqual(dnsq["frame"]["protocols"], ["eth", "ethertype", "ip", "udp", "dns"])

    def test_packet_lengths(self):
        for i, p in enumerate(self.demo_json):
            self.assertEqual(p["frame"]["len"], len(self.demo_frames[i][1]), f"frame {i + 1}")
            self.assertEqual(p["frame"]["cap_len"], len(self.demo_frames[i][1]))


class TestTextOutputs(CwTestCase):
    def test_table_output(self):
        r = run(["-r", self.demo_pcap])
        self.assertEqual(r.returncode, 0)
        lines = r.stdout.strip().split("\n")
        self.assertEqual(len(lines), self.npackets + 1)
        self.assertIn("No.", lines[0])
        self.assertIn("Info", lines[0])
        self.assertIn("Standard query 0x1a2b A example.com", r.stdout)
        self.assertIn("GET /index.html HTTP/1.1", r.stdout)

    def test_table_quiet(self):
        r = run(["-r", self.demo_pcap, "-q"])
        lines = r.stdout.strip().split("\n")
        self.assertEqual(len(lines), self.npackets)
        self.assertNotIn("No.", lines[0])

    def test_table_no_color(self):
        r = run(["-r", self.demo_pcap, "--no-color"])
        self.assertNotIn("\x1b[", r.stdout)

    def test_detail_tree_single_frame(self):
        r = run(["-r", self.demo_pcap, "-x", "3"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("Frame 3:", r.stdout)
        self.assertIn("Ethernet II, Src: 02:00:00:00:00:01, Dst: 02:00:00:00:00:02", r.stdout)
        self.assertIn("Internet Protocol Version 4, Src: 10.0.0.5, Dst: 10.0.0.53", r.stdout)
        self.assertIn("User Datagram Protocol, Src Port: 53000, Dst Port: 53", r.stdout)
        self.assertIn("Domain Name System (query)", r.stdout)
        self.assertIn("example.com: type A, class IN", r.stdout)
        self.assertIn("Header Checksum:", r.stdout)
        self.assertIn("validation correct", r.stdout)

    def test_detail_http_tree(self):
        p = self.find(lambda q: q.get("http", {}).get("request") is True)
        r = run(["-r", self.demo_pcap, "-x", str(p["frame"]["number"])])
        self.assertIn("Transmission Control Protocol", r.stdout)
        self.assertIn("Hypertext Transfer Protocol", r.stdout)
        self.assertIn("Request URI: /index.html", r.stdout)
        self.assertIn("Host: example.com", r.stdout)

    def test_detail_tls_tree(self):
        p = self.find(lambda q: q.get("tls", {}).get("handshake_type") == 1)
        r = run(["-r", self.demo_pcap, "-x", str(p["frame"]["number"])])
        self.assertIn("Transport Layer Security", r.stdout)
        self.assertIn("Server Name Indication: api.example.com", r.stdout)
        self.assertIn("ALPN Protocol: h2", r.stdout)

    def test_hex_single_frame(self):
        r = run(["-r", self.demo_pcap, "--hex", "1"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("0000  ", r.stdout)
        self.assertIn("ff ff ff ff ff ff 02 00  00 00 00 01 08 06", r.stdout)
        self.assertIn("0010  08 00 06 04 00 01 02 00", r.stdout)
        self.assertIn("..", r.stdout)  # ASCII column

    def test_hex_zero_frame_is_error(self):
        r = run(["-r", self.demo_pcap, "--hex", "0"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("does not exist", r.stderr)

    def test_hex_all(self):
        r = run(["-r", self.demo_pcap, "-T", "hex"])
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.count("Frame "), self.npackets)

    def test_fields_output(self):
        r = run(["-r", self.demo_pcap, "-T", "fields", "-e", "frame.number", "-e", "protocol", "-e", "info"])
        lines = r.stdout.strip().split("\n")
        self.assertEqual(len(lines), self.npackets)
        self.assertIn("3\tDNS\tStandard query 0x1a2b A example.com", lines[2])

    def test_fields_header_and_separator(self):
        r = run(["-r", self.demo_pcap, "-T", "fields", "-E", "header=y", "-E", "separator=,",
                 "-e", "frame.number", "-e", "ip.src", "-e", "tcp.port"])
        lines = r.stdout.strip().split("\n")
        self.assertEqual(lines[0], "frame.number,ip.src,tcp.port")
        self.assertEqual(len(lines), self.npackets + 1)
        dns_line = lines[3].split(",")
        self.assertEqual(dns_line[0], "3")
        self.assertEqual(dns_line[1], "10.0.0.5")
        self.assertEqual(dns_line[2], "")

    def test_fields_multi_value_port(self):
        r = run(["-r", self.demo_pcap, "-T", "fields", "-e", "tcp.port", "-Y", 'http.request.method == "GET"'])
        self.assertEqual(r.stdout.strip(), "52344,80")

    def test_csv_output(self):
        r = run(["-r", self.demo_pcap, "-T", "csv"])
        lines = r.stdout.strip().split("\n")
        self.assertEqual(lines[0], "frame.number,frame.time_epoch,src,dst,protocol,frame.len,info")
        self.assertEqual(len(lines), self.npackets + 1)
        self.assertIn("10.0.0.5,10.0.0.53", lines[3])

    def test_bad_E_option(self):
        r = run(["-r", self.demo_pcap, "-T", "fields", "-e", "frame.number", "-E", "bogus=1"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("unknown -E option", r.stderr)


class TestFilters(CwTestCase):
    def count(self, expr):
        r = run(["-r", self.demo_pcap, "-Y", expr, "-T", "fields", "-e", "frame.number"])
        self.assertEqual(r.returncode, 0, f"{expr}: {r.stderr}")
        out = r.stdout.strip()
        return len(out.split("\n")) if out else 0

    def numbers(self, expr):
        r = run(["-r", self.demo_pcap, "-Y", expr, "-T", "fields", "-e", "frame.number"])
        self.assertEqual(r.returncode, 0, r.stderr)
        return [int(x) for x in r.stdout.split()]

    def test_protocol_filters(self):
        json_pkts = self.demo_json
        self.assertEqual(self.count("arp"), sum(1 for p in json_pkts if p["protocol"] == "ARP"))
        self.assertEqual(self.count("dns"), sum(1 for p in json_pkts if "dns" in p))
        self.assertEqual(self.count("http"), sum(1 for p in json_pkts if "http" in p))
        self.assertEqual(self.count("tls"), sum(1 for p in json_pkts if "tls" in p))
        self.assertEqual(self.count("icmp"), sum(1 for p in json_pkts if "icmp" in p))
        self.assertEqual(self.count("icmpv6"), sum(1 for p in json_pkts if "icmpv6" in p))
        self.assertEqual(self.count("vlan"), 1)
        self.assertEqual(self.count("ipv6"), sum(1 for p in json_pkts if "ipv6" in p))
        self.assertEqual(self.count("tcp"), sum(1 for p in json_pkts if "tcp" in p))
        self.assertEqual(self.count("udp"), sum(1 for p in json_pkts if "udp" in p))

    def test_boolean_combinations(self):
        total = self.npackets
        arp = self.count("arp")
        dns = self.count("dns")
        self.assertEqual(self.count("arp or dns"), arp + dns)
        self.assertEqual(self.count("arp || dns"), arp + dns)
        self.assertEqual(self.count("arp and dns"), 0)
        self.assertEqual(self.count("!arp"), total - arp)
        self.assertEqual(self.count("!(arp or dns)"), total - arp - dns)
        self.assertEqual(self.count("not arp and not dns"), total - arp - dns)
        self.assertEqual(self.count("(arp or icmp) and udp"), 0)
        self.assertEqual(self.count("(arp or dns) and udp"), self.count("dns"))
        self.assertEqual(self.count("tcp and (http or tls)"), self.count("http") + self.count("tls"))

    def test_host_and_port_shorthand(self):
        self.assertEqual(self.count("host 10.0.0.5"), self.count("ip.addr == 10.0.0.5 or arp.src.proto_ipv4 == 10.0.0.5 or arp.dst.proto_ipv4 == 10.0.0.5"))
        self.assertEqual(self.count("src host 10.0.0.5"), self.count("ip.src == 10.0.0.5 or arp.src.proto_ipv4 == 10.0.0.5"))
        self.assertEqual(self.count("dst host 10.0.0.53"), self.count("ip.dst == 10.0.0.53"))
        self.assertEqual(self.count("port 53"), self.count("udp.port == 53") + self.count("tcp.port == 53"))
        self.assertEqual(self.count("src port 53000"), sum(1 for p in self.demo_json if p.get("udp", {}).get("src_port") == 53000))
        self.assertEqual(self.count("dst port 53"), sum(1 for p in self.demo_json if p.get("udp", {}).get("dst_port") == 53))
        self.assertEqual(self.count("port 443"), self.count("tcp.port == 443"))

    def test_field_comparisons(self):
        self.assertEqual(self.count('http.request.method == "GET"'), 1)
        self.assertEqual(self.count("http.request.method == GET"), 1)
        self.assertEqual(self.count("http.request.uri == /index.html"), 1)
        self.assertEqual(self.count("http.host contains \"example\""), 1)
        self.assertEqual(self.count("http.response.code == 200"), self.count("http.response.code"))
        self.assertEqual(self.count("http.response.code >= 200 and http.response.code < 300"), self.count("http.response.code"))
        self.assertEqual(self.count("dns.qry.name contains example"), sum(1 for p in self.demo_json if p.get("dns", {}).get("qname", "").find("example") >= 0))
        self.assertEqual(self.count("tcp.flags.syn == 1"), self.count("tcp.flags.syn"))
        self.assertEqual(self.count("tcp.flags.syn == 1 and tcp.flags.ack == 1"), 2)
        self.assertEqual(self.count("tcp.flags.rst == 1"), 0)
        self.assertEqual(self.count("tcp.flags.fin == 1"), 1)
        self.assertEqual(self.count("ip.ttl == 64"), self.count("ip.ttl"))
        self.assertEqual(self.count("ip.ttl > 64"), 0)
        self.assertEqual(self.count("ip.ttl >= 64 and ip.ttl <= 64"), self.count("ip.ttl"))
        self.assertEqual(self.count("tls.handshake.extensions_server_name == api.example.com"), 1)
        self.assertEqual(self.count("dns.flags.response == 1"), sum(1 for p in self.demo_json if p.get("dns", {}).get("response")))
        self.assertEqual(self.count("dns.flags.rcode == 3"), 1)
        self.assertEqual(self.count("icmp.type == 8"), 1)
        self.assertEqual(self.count("icmpv6.type == 129"), 1)
        self.assertEqual(self.count("vlan.id == 100"), 1)
        self.assertEqual(self.count("frame.len > 100"), sum(1 for p in self.demo_json if p["frame"]["len"] > 100))
        self.assertEqual(self.count("frame.number <= 4"), 4)
        self.assertEqual(self.count('eth.src == 02:00:00:00:00:01'), sum(1 for p in self.demo_json if p["src"] and p["frame"]["protocols"][0] == "eth" and p.get("eth", {}).get("src") == "02:00:00:00:00:01"))
        self.assertEqual(self.count("tcp.port != 80"), self.count("tcp") - self.count("port 80"))
        self.assertEqual(self.count("http.server contains cwireshark"), self.count("http.server"))

    def test_ip_fragment_filter(self):
        self.assertEqual(self.count("ip.is_fragment == 1"), 0)

    def test_filter_exit_code_on_error(self):
        for bad in ("(", "tcp and", "port", "host", "tcp.port ~= 1", "frame.len >", "and tcp"):
            r = run(["-r", self.demo_pcap, "-Y", bad, "-T", "fields", "-e", "frame.number"])
            self.assertEqual(r.returncode, 2, bad)
            self.assertIn("invalid filter", r.stderr, bad)

    def test_fields_on_filtered_empty_result(self):
        r = run(["-r", self.demo_pcap, "-Y", "tcp.port == 9", "-T", "fields", "-e", "frame.number"])
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip(), "")
        r = run(["-r", self.demo_pcap, "-Y", "tcp.port == 9"])
        self.assertEqual(r.returncode, 0)
        self.assertEqual(r.stdout.strip().split("\n")[0].split(), ["No.", "Time", "Source", "Destination", "Protocol", "Length", "Info"])
        self.assertEqual(len(r.stdout.strip().split("\n")), 1)


class TestFileRoundTrip(CwTestCase):
    def test_filtered_export(self):
        out = os.path.join(self.tmp, "http-only.pcap")
        r = run(["-r", self.demo_pcap, "-Y", "http", "-w", out])
        self.assertEqual(r.returncode, 0, r.stderr)
        linktype, pkts = read_pcap(out)
        self.assertEqual(linktype, 1)
        self.assertEqual(len(pkts), self.count("http"))
        r2 = run(["-r", out, "-T", "json"])
        self.assertEqual(r2.returncode, 0)
        js = json.loads(r2.stdout)
        self.assertTrue(all("http" in p for p in js))
        self.assertEqual([p["frame"]["number"] for p in js], list(range(1, len(pkts) + 1)))

    def count(self, expr):
        r = run(["-r", self.demo_pcap, "-Y", expr, "-T", "fields", "-e", "frame.number"])
        return len(r.stdout.split())

    def test_full_export_roundtrip_preserves_bytes(self):
        out = os.path.join(self.tmp, "all.pcap")
        r = run(["-r", self.demo_pcap, "-w", out])
        self.assertEqual(r.returncode, 0, r.stderr)
        _, pkts = read_pcap(out)
        self.assertEqual(len(pkts), self.npackets)
        for i, (ts, data) in enumerate(pkts):
            orig_ts, orig_data = self.demo_frames[i]
            self.assertEqual(data, orig_data)
            self.assertAlmostEqual(ts, orig_ts, places=5)
        r2 = run(["-r", out, "-T", "json"])
        js = json.loads(r2.stdout)
        self.assertEqual([p["frame"]["len"] for p in js], [p["frame"]["len"] for p in self.demo_json])

    def test_pcapng_input(self):
        ng = os.path.join(self.tmp, "demo.pcapng")
        pcapgen.write_pcapng(ng, pcapgen.build_demo_capture())
        r = run(["-r", ng, "-T", "json"])
        self.assertEqual(r.returncode, 0, r.stderr)
        js = json.loads(r.stdout)
        self.assertEqual(len(js), self.npackets)
        self.assertEqual([p["protocol"] for p in js], [p["protocol"] for p in self.demo_json])
        self.assertEqual([p["info"] for p in js], [p["info"] for p in self.demo_json])
        self.assertEqual([p["frame"]["len"] for p in js], [p["frame"]["len"] for p in self.demo_json])

    def test_big_endian_input(self):
        be = os.path.join(self.tmp, "demo-be.pcap")
        pcapgen.write_pcap(be, pcapgen.build_demo_capture(), big_endian=True)
        r = run(["-r", be, "-T", "json"])
        self.assertEqual(r.returncode, 0, r.stderr)
        js = json.loads(r.stdout)
        self.assertEqual(len(js), self.npackets)
        self.assertEqual(js[2]["info"], self.demo_json[2]["info"])
        self.assertEqual(js[2]["dns"]["qname"], "example.com")

    def test_nanosecond_input(self):
        ns = os.path.join(self.tmp, "demo-ns.pcap")
        frames = pcapgen.build_demo_capture()
        pcapgen.write_pcap(ns, frames, nano=True)
        r = run(["-r", ns, "-T", "json"])
        self.assertEqual(r.returncode, 0, r.stderr)
        js = json.loads(r.stdout)
        self.assertEqual(len(js), self.npackets)
        for i, p in enumerate(js):
            ts = float(p["frame"]["time_epoch"])
            self.assertAlmostEqual(ts, frames[i][0], places=6)


class TestFollowAndStats(CwTestCase):
    def test_streams_list(self):
        r = run(["-r", self.demo_pcap, "--streams"])
        self.assertEqual(r.returncode, 0, r.stderr)
        lines = r.stdout.strip().split("\n")
        self.assertEqual(lines[0], "TCP streams: 2")
        self.assertIn("52344", r.stdout)
        self.assertIn("50123", r.stdout)
        self.assertIn("Client", lines[1])

    def test_follow_http_stream(self):
        r = run(["-r", self.demo_pcap, "--follow", "0"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Follow: TCP stream 0", r.stdout)
        self.assertIn("[client -> server]", r.stdout)
        self.assertIn("[server -> client]", r.stdout)
        self.assertIn("GET /index.html HTTP/1.1", r.stdout)
        self.assertIn("Host: example.com", r.stdout)
        self.assertIn("HTTP/1.1 200 OK", r.stdout)
        self.assertIn("Hello from cwireshark", r.stdout)
        # split request must be reassembled into one contiguous line stream
        self.assertEqual(r.stdout.count("GET /index.html HTTP/1.1"), 1)

    def test_follow_hex(self):
        r = run(["-r", self.demo_pcap, "--follow", "0", "--follow-format", "hex"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("47 45 54 20 2f 69 6e 64  65 78", r.stdout)  # "GET /index"

    def test_follow_tls_stream(self):
        r = run(["-r", self.demo_pcap, "--follow", "1"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("50123", r.stdout)
        self.assertIn("server -> client", r.stdout)

    def test_follow_missing_stream(self):
        r = run(["-r", self.demo_pcap, "--follow", "9"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("no TCP stream 9", r.stderr)

    def test_bad_follow_format(self):
        r = run(["-r", self.demo_pcap, "--follow", "0", "--follow-format", "xml"])
        self.assertEqual(r.returncode, 2)
        self.assertIn("follow-format", r.stderr)

    def test_stats_summary(self):
        r = run(["-r", self.demo_pcap, "-z", "summary"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Capture summary", r.stdout)
        self.assertIn(f"Packets (displayed): {self.npackets} of {self.npackets}", r.stdout)
        self.assertIn("Average size", r.stdout)
        self.assertIn("Duration", r.stdout)

    def test_stats_hierarchy(self):
        r = run(["-r", self.demo_pcap, "-z", "hierarchy"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Protocol hierarchy statistics", r.stdout)
        self.assertIn("100.0%", r.stdout)
        counts = {}
        for p in self.demo_json:
            for proto in p["frame"]["protocols"]:
                if proto in ("ethertype", "frame"):
                    continue
                counts[proto] = counts.get(proto, 0) + 1
        for proto in counts:
            self.assertRegex(r.stdout, rf"\n\s+{proto}\s+\d+\s+", proto)
        for leaf in ("http", "tls", "icmp", "icmpv6", "arp"):
            self.assertRegex(r.stdout, rf"\n\s+{leaf}\s+{counts[leaf]}\s+", leaf)
        self.assertRegex(r.stdout, r"\n\s+dns\s+6\s+")
        self.assertRegex(r.stdout, r"\n\s+dns\s+1\s+")
        # child rows are indented more than their parent row
        lines = r.stdout.split("\n")
        eth_line = next(l for l in lines if l.strip().startswith("eth "))
        tcp_line = next(l for l in lines if l.strip().startswith("tcp "))
        http_line = next(l for l in lines if l.strip().startswith("http "))
        indent = lambda l: len(l) - len(l.lstrip())
        self.assertLess(indent(eth_line), indent(tcp_line))
        self.assertLess(indent(tcp_line), indent(http_line))

    def test_stats_conversations(self):
        r = run(["-r", self.demo_pcap, "-z", "conv"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Conversations", r.stdout)
        self.assertIn("10.0.0.5:52344", r.stdout)
        self.assertIn("10.0.0.2:80", r.stdout)
        self.assertIn("UDP", r.stdout)
        self.assertIn("TCP", r.stdout)

    def test_stats_endpoints(self):
        r = run(["-r", self.demo_pcap, "-z", "endpoints"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Endpoints", r.stdout)
        self.assertIn("IPv4", r.stdout)
        self.assertIn("IPv6", r.stdout)
        self.assertIn("TCP port", r.stdout)
        self.assertIn("02:00:00:00:00:01", r.stdout)

    def test_stats_io(self):
        r = run(["-r", self.demo_pcap, "-z", "io"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("IO statistics", r.stdout)
        self.assertIn("Histogram", r.stdout)
        self.assertIn("#", r.stdout)

    def test_stats_multiple_and_unknown(self):
        r = run(["-r", self.demo_pcap, "-z", "summary", "-z", "conv"])
        self.assertIn("Capture summary", r.stdout)
        self.assertIn("Conversations", r.stdout)
        r2 = run(["-r", self.demo_pcap, "-z", "nope"])
        self.assertIn("Unknown statistics module", r2.stdout)

    def test_stats_respect_filter(self):
        r = run(["-r", self.demo_pcap, "-Y", "arp", "-z", "summary"])
        self.assertIn(f"Packets (displayed): 2 of {self.npackets}", r.stdout)
        r2 = run(["-r", self.demo_pcap, "-Y", "tcp.port == 9", "-z", "summary"])
        self.assertIn("Packets: 0", r2.stdout)


LOOPBACK = "lo0" if sys.platform == "darwin" else "lo"
CAN_LIVE_CAPTURE = (os.environ.get("CI") != "true"
                   and (sys.platform == "darwin" or os.geteuid() == 0))


class TestLiveCapture(CwTestCase):
    def test_list_interfaces(self):
        r = run(["-D"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("Interfaces:", r.stdout)
        self.assertIn(LOOPBACK, r.stdout)

    def test_bad_interface(self):
        r = run(["-i", "cw-no-such-iface0", "-c", "1"])
        self.assertEqual(r.returncode, 1)
        self.assertIn("cannot capture", r.stderr)

    @unittest.skipUnless(CAN_LIVE_CAPTURE, "live packet capture needs a permitted capture device (not available on hosted CI)")
    def test_live_capture_loopback(self):
        port = 54321
        env = dict(os.environ)
        proc = subprocess.Popen([BIN, "-i", LOOPBACK, "-a", "3", "-Y", f"udp.port == {port}",
                                 "--no-color"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, env=env)
        try:
            time.sleep(0.8)
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            payload = b"cwireshark-live-smoke"
            for _ in range(6):
                sock.sendto(payload, ("127.0.0.1", port))
                time.sleep(0.15)
            sock.close()
            out, err = proc.communicate(timeout=20)
        finally:
            if proc.poll() is None:
                proc.kill()
        self.assertEqual(proc.returncode, 0, err)
        self.assertIn(str(port), out)
        self.assertIn("UDP", out)

    @unittest.skipUnless(CAN_LIVE_CAPTURE, "live packet capture needs a permitted capture device (not available on hosted CI)")
    def test_live_capture_write_file(self):
        outfile = os.path.join(self.tmp, "live.pcap")
        port = 54322
        proc = subprocess.Popen([BIN, "-i", LOOPBACK, "-a", "3", "-w", outfile, "-Y", f"udp.port == {port}"],
                                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        try:
            time.sleep(0.8)
            sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
            for _ in range(4):
                sock.sendto(b"live-pcap-test", ("127.0.0.1", port))
                time.sleep(0.15)
            sock.close()
            out, err = proc.communicate(timeout=20)
        finally:
            if proc.poll() is None:
                proc.kill()
        self.assertEqual(proc.returncode, 0, err)
        linktype, pkts = read_pcap(outfile)
        self.assertGreaterEqual(len(pkts), 2)
        r = run(["-r", outfile, "-Y", f"udp.port == {port}", "-T", "fields", "-e", "udp.dstport"])
        self.assertIn(str(port), r.stdout)
        self.assertGreaterEqual(len(r.stdout.split()), 2)


class TuiSession:
    """Drive the TUI through a real pseudo-terminal."""

    def __init__(self, args, rows=40, cols=120):
        self.master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", rows, cols, 0, 0))
        env = dict(os.environ)
        env["TERM"] = "xterm-256color"
        self.proc = subprocess.Popen([BIN] + args, stdin=slave, stdout=slave, stderr=slave, env=env,
                                     close_fds=True)
        os.close(slave)
        self.buffer = b""

    def pump(self, seconds=0.35):
        end = time.time() + seconds
        while time.time() < end:
            r, _, _ = select.select([self.master], [], [], 0.05)
            if self.master in r:
                try:
                    chunk = os.read(self.master, 65536)
                except OSError:
                    break
                if not chunk:
                    break
                self.buffer += chunk
        return self.text()

    def text(self):
        return self.buffer.decode("utf-8", "replace")

    def send(self, data, wait=0.35):
        os.write(self.master, data if isinstance(data, bytes) else data.encode())
        return self.pump(wait)

    def wait_for(self, needle, timeout=5.0):
        end = time.time() + timeout
        while time.time() < end:
            if needle in self.pump(0.15):
                return True
        return needle in self.text()

    def close(self):
        try:
            if self.proc.poll() is None:
                self.proc.kill()
        except OSError:
            pass
        try:
            os.close(self.master)
        except OSError:
            pass


class TestTui(CwTestCase):
    def start(self, extra=None):
        args = ["-r", self.demo_pcap, "--tui"] + (extra or [])
        return TuiSession(args)

    def test_tui_draws_three_panes_and_quits(self):
        t = self.start()
        try:
            self.assertTrue(t.wait_for("Packet 1 details"), "detail pane title")
            text = t.text()
            self.assertIn("cwireshark 1.0.0", text)
            self.assertIn("Packet bytes", text)
            self.assertIn("Protocol", text)
            self.assertIn("Standard query", text)
            self.assertIn("Address Resolution Protocol", text)
            t.send("g")
            t.send("3\r")
            self.assertTrue(t.wait_for("Packet 3 details"), "frame 3 selected")
            t.send("\t")
            t.send("j" * 30)
            self.assertTrue(t.wait_for("Domain Name System"), "DNS detail tree after scrolling")
            self.assertIn("Transaction ID: 0x1a2b", t.text())
            t.send("j" * 6)
            self.assertTrue(t.wait_for("example.com: type A, class IN"), "DNS question line")
            out = t.send("q", 0.5)
            self.assertEqual(t.proc.wait(timeout=5), 0)
            self.assertIn("\x1b[?1049l", out)
        finally:
            t.close()

    def test_tui_filter_prompt_applies_filter(self):
        t = self.start()
        try:
            self.assertTrue(t.wait_for("Packet 1 details"))
            t.send("f")
            self.assertTrue(t.wait_for("Filter: "))
            t.send("arp")
            t.send("\r")
            self.assertTrue(t.wait_for("Filter applied: 2 of"), t.text()[-400:])
            t.send("c")
            self.assertTrue(t.wait_for(f"packets {self.npackets}/{self.npackets}"))
        finally:
            t.send("q")
            t.close()

    def test_tui_invalid_filter_message(self):
        t = self.start()
        try:
            self.assertTrue(t.wait_for("Packet 1 details"))
            t.send("f")
            t.send("tcp.port ==")
            t.send("\r")
            self.assertTrue(t.wait_for("Invalid filter"), t.text()[-400:])
        finally:
            t.send("q")
            t.close()

    def test_tui_stats_overlay(self):
        t = self.start()
        try:
            self.assertTrue(t.wait_for("Packet 1 details"))
            t.send("s")
            self.assertTrue(t.wait_for("Protocol hierarchy statistics"))
            self.assertIn("stats: hierarchy", t.text())
            t.send("3")
            self.assertTrue(t.wait_for("Conversations"))
            t.send("q")
            self.assertIn("Packet 1 details", t.pump(0.4))
        finally:
            t.send("q")
            t.close()

    def test_tui_follow_stream_overlay(self):
        t = self.start()
        try:
            self.assertTrue(t.wait_for("Packet 1 details"))
            # jump to the first HTTP packet (frame 6)
            t.send("g")
            t.send("6\r")
            self.assertTrue(t.wait_for("Packet 6 details"), t.text()[-600:])
            t.send("F")
            self.assertTrue(t.wait_for("Follow: TCP stream"))
            self.assertIn("client -> server", t.text())
            t.send("t")
            self.assertTrue(t.wait_for("47 45 54"))
        finally:
            t.send("q")
            t.close()

    def test_tui_help_overlay_and_navigation(self):
        t = self.start()
        try:
            self.assertTrue(t.wait_for("Packet 1 details"))
            t.send("?")
            self.assertTrue(t.wait_for("key reference"))
            t.send("q")
            self.assertIn("Packet 1 details", t.pump(0.4))
            t.send("j")
            t.send("\t")
            self.assertIn("Packet", t.pump(0.4))
        finally:
            t.send("q")
            t.close()

    def test_tui_start_frame_argument(self):
        t = self.start(["6"])
        try:
            self.assertTrue(t.wait_for("Packet 6 details"), t.text()[-600:])
        finally:
            t.send("q")
            t.close()


if __name__ == "__main__":
    unittest.main(verbosity=2)
