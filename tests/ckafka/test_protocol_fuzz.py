"""Protocol fuzz and abrupt-disconnect tests for the ckafka broker."""
import os
import random
import socket
import struct
import sys
import tempfile
import threading
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
from test_ckafka import Broker, ck, free_port  # noqa: E402


class ProtocolFuzzTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.dir = tempfile.mkdtemp(prefix="ckafka-fuzz-")
        cls.broker = Broker(cls.dir)
        cls.broker.start()
        cls.host, port = cls.broker.addr.rsplit(":", 1)
        cls.port = int(port)

    @classmethod
    def tearDownClass(cls):
        cls.broker.stop()

    def _assert_healthy(self):
        p = ck("ping", broker=self.broker.addr)
        self.assertEqual(p.returncode, 0, p.stderr)
        return p

    def test_seeded_random_bytes_never_kill_broker(self):
        rng = random.Random(20261227)
        for _ in range(25):
            s = socket.create_connection((self.host, self.port), timeout=3)
            try:
                s.sendall(bytes(rng.randrange(256) for _ in range(rng.randint(1, 60))))
                s.settimeout(0.1)
                try:
                    s.recv(64)
                except socket.timeout:
                    pass
            except OSError:
                pass
            finally:
                s.close()
        ping = self._assert_healthy()
        self.assertIn("ckafka", ping.stdout)

    def test_partial_frames_and_abrupt_disconnects(self):
        payloads = [
            b"",
            b"\x00\x00",
            b"\x00\x00\x00\x01",
            b"\x00\x00\x00\x10\x00\x0f",
            b"\x00\x00\x00\x10\x00\x0f\x00\x00\x00\x02",
            struct.pack(">IHI", 6, 15, 1),
        ]
        for data in payloads:
            s = socket.create_connection((self.host, self.port), timeout=3)
            try:
                if data:
                    s.sendall(data)
            finally:
                s.close()
        self._assert_healthy()

    def test_length_prefixed_fuzz_payloads_use_valid_framing(self):
        rng = random.Random(777)
        for _ in range(20):
            body = bytes(rng.randrange(256) for _ in range(rng.randint(0, 24)))
            # api_key must be >= 0; pick an arbitrary 16-bit api key
            frame = struct.pack(">IH", len(body) + 2, rng.randrange(0, 65535)) + body
            s = socket.create_connection((self.host, self.port), timeout=3)
            try:
                s.sendall(frame)
                s.settimeout(0.2)
                try:
                    s.recv(256)
                except socket.timeout:
                    pass
            except OSError:
                pass
            finally:
                s.close()
        self._assert_healthy()

    def test_aborted_extended_frames_keep_topics_usable(self):
        topic = "fuzz_topic"
        ck("topic", "create", topic, "--partitions", "1", broker=self.broker.addr, check=False)
        # start a produce frame and drop it half-way
        s = socket.create_connection((self.host, self.port), timeout=3)
        s.sendall(struct.pack(">IH", 100, 0) + struct.pack(">I", 1) + b"half")
        s.close()
        # normal client still produces and consumes
        ck("produce", topic, "--value", "one", broker=self.broker.addr)
        out = ck("consume", topic, "--max", "1", broker=self.broker.addr)
        self.assertIn("one", out.stdout)
        ck("topic", "delete", topic, broker=self.broker.addr, check=False)

    def test_concurrent_malformed_clients_during_produce(self):
        topic = "fuzz_conc"
        ck("topic", "create", topic, "--partitions", "1", broker=self.broker.addr, check=False)
        errors = []

        def fuzzer():
            rng = random.Random(threading.get_ident())
            for _ in range(8):
                try:
                    s = socket.create_connection((self.host, self.port), timeout=2)
                    s.sendall(bytes(rng.randrange(256) for _ in range(rng.randint(1, 30))))
                    s.close()
                except OSError as e:
                    errors.append(e)

        def producer():
            for i in range(10):
                p = ck("produce", topic, "--value", "m%d" % i, broker=self.broker.addr, check=False)
                if p.returncode != 0:
                    errors.append((i, p.returncode, p.stderr[:120]))

        threads = [threading.Thread(target=fuzzer) for _ in range(3)]
        threads.append(threading.Thread(target=producer))
        for t in threads:
            t.start()
        for t in threads:
            t.join()
        self.assertEqual(errors, [])
        self._assert_healthy()
        ck("topic", "delete", topic, broker=self.broker.addr, check=False)


if __name__ == "__main__":
    unittest.main(verbosity=2)
