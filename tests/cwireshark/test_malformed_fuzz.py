"""Malformed-capture and fuzz tests for cwireshark.

Mutates and truncates real pcaps/pcapng files at deterministic offsets and
asserts the analyzer never crashes or hangs; JSON output must always be valid
UTF-8/JSON even when packet payloads contain arbitrary bytes.
"""
import json
import os
import random
import struct
import subprocess
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
BIN = os.path.join(ROOT, "apps", "cwireshark", "bin", "cwireshark")
sys.path.insert(0, HERE)
import pcapgen  # noqa: E402


def run_bytes(args, timeout=10):
    return subprocess.run([BIN] + args, capture_output=True, timeout=timeout)


class MalformedCaptureTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.mkdtemp(prefix="cwireshark-fuzz-")
        cls.pcap = os.path.join(cls.tmp, "demo.pcap")
        pcapgen.write_pcap(cls.pcap, pcapgen.build_demo_capture())
        cls.data = open(cls.pcap, "rb").read()

    def _check(self, data, name="case.pcap", flags=None):
        path = os.path.join(self.tmp, name)
        with open(path, "wb") as f:
            f.write(data)
        args = ["-r", path] + (flags or ["-T", "json"])
        r = run_bytes(args)
        self.assertIn(r.returncode, (0, 1, 2), (name, r.returncode, r.stderr[:200]))
        if r.returncode == 0 and "json" in args:
            text = r.stdout.decode("utf-8")  # must be valid UTF-8
            json.loads(text)
        return r

    def test_truncations_never_crash(self):
        cuts = sorted(set([0, 1, 2, 4, 10, 16, 23, 24, 25, 30, 40, len(self.data) // 4,
                           len(self.data) // 2, len(self.data) - 30, len(self.data) - 1]))
        for cut in cuts:
            self._check(self.data[:cut], name="trunc_%d.pcap" % cut)

    def test_seeded_mutations_never_crash_and_json_stays_valid(self):
        rng = random.Random(20261227)
        for i in range(60):
            b = bytearray(self.data)
            for _ in range(rng.randint(1, 4)):
                b[rng.randrange(len(b))] = rng.randrange(256)
            self._check(bytes(b), name="mut_%d.pcap" % i)

    def test_crafted_packet_headers_are_bounded(self):
        # pcap global header followed by one packet record with an absurd caplen
        hdr = struct.pack("<IHHiIII", 0xA1B2C3D4, 2, 4, 0, 0, 262144, 1)
        for caplen, origlen in [(0xFFFFFFF0, 0xFFFFFFF0), (0, 0), (64, 8), (8, 64)]:
            rec = struct.pack("<IIII", 0, 0, caplen, origlen) + b"\x00" * 8
            self._check(hdr + rec, name="hdr_%d_%d.pcap" % (caplen, origlen))

    def test_empty_pcap_with_only_header(self):
        r = self._check(self.data[:24], name="empty.pcap")
        if r.returncode == 0:
            out = json.loads(r.stdout.decode("utf-8"))
            packets = out if isinstance(out, list) else out.get("packets", [])
            self.assertEqual(len(packets), 0)

    def test_truncated_pcapng_blocks_never_crash(self):
        ng = os.path.join(self.tmp, "demo.pcapng")
        pcapgen.write_pcapng(ng, pcapgen.build_demo_capture())
        data = open(ng, "rb").read()
        rng = random.Random(777)
        for cut in [0, 4, 8, 20, 28, 40, len(data) // 2, len(data) - 16, len(data) - 1]:
            self._check(data[:cut], name="ng_trunc_%d.pcapng" % cut)
        for i in range(10):
            b = bytearray(data)
            b[rng.randrange(len(b))] = rng.randrange(256)
            self._check(bytes(b), name="ng_mut_%d.pcapng" % i)

    def test_json_escapes_non_utf8_dns_name(self):
        # A DNS response whose QNAME contains a non-UTF-8 byte must still
        # produce valid JSON (regression: raw 0xff was emitted verbatim).
        frame = pcapgen.f_dns_response(0x1A2B, "example.com", "93.184.216.34")
        mutated = bytearray(frame.replace(b"example", b"ex\xffmp!", 1))
        p = os.path.join(self.tmp, "badname.pcap")
        pcapgen.write_pcap(p, [bytes(mutated)])
        r = run_bytes(["-r", p, "-T", "json"])
        self.assertEqual(r.returncode, 0, r.stderr[:200])
        text = r.stdout.decode("utf-8")
        parsed = json.loads(text)
        self.assertTrue(parsed)


if __name__ == "__main__":
    unittest.main(verbosity=2)
