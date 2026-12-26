"""Minimal RTMP 1.0 ingest server used by the cobs streaming tests.

It performs the simple handshake, parses the client's chunk stream (fmt 0-3,
Set Chunk Size, AMF0 commands), answers connect / createStream / publish the
way an ingest server does, and records every published FLV AVC video tag into
an .flv file that ffprobe can verify.
"""
import socket
import struct
import threading
import time


def amf_string(s: str) -> bytes:
    b = s.encode("utf-8")
    return b"\x02" + struct.pack(">H", len(b)) + b


def amf_number(v: float) -> bytes:
    return b"\x00" + struct.pack(">d", float(v))


def amf_bool(v: bool) -> bytes:
    return b"\x01" + (b"\x01" if v else b"\x00")


def amf_null() -> bytes:
    return b"\x05"


def amf_object(pairs) -> bytes:
    out = b"\x03"
    for k, v in pairs:
        kb = k.encode("utf-8")
        out += struct.pack(">H", len(kb)) + kb + v
    return out + b"\x00\x00\x09"


def amf_decode_strings(payload: bytes):
    """Returns the top-level string and number values of an AMF0 command."""
    out = []
    i = 0
    n = len(payload)
    while i < n:
        t = payload[i]
        i += 1
        if t == 0x00 and i + 8 <= n:
            out.append(struct.unpack(">d", payload[i:i + 8])[0])
            i += 8
        elif t == 0x01 and i + 1 <= n:
            out.append(payload[i])
            i += 1
        elif t == 0x02 and i + 2 <= n:
            ln = struct.unpack(">H", payload[i:i + 2])[0]
            i += 2
            out.append(payload[i:i + ln].decode("utf-8", "replace"))
            i += ln
        elif t == 0x03:
            # object: skip properties, remember key/value strings
            while i + 2 <= n:
                kl = struct.unpack(">H", payload[i:i + 2])[0]
                i += 2
                if kl == 0:
                    if i < n and payload[i] == 0x09:
                        i += 1
                    break
                key = payload[i:i + kl].decode("utf-8", "replace")
                i += kl
                if i >= n:
                    break
                vt = payload[i]
                if vt == 0x02 and i + 3 <= n:
                    vl = struct.unpack(">H", payload[i + 1:i + 3])[0]
                    val = payload[i + 3:i + 3 + vl].decode("utf-8", "replace")
                    out.append(f"{key}={val}")
                    i += 3 + vl
                elif vt == 0x00 and i + 9 <= n:
                    out.append(f"{key}={struct.unpack('>d', payload[i + 1:i + 9])[0]}")
                    i += 9
                elif vt == 0x01 and i + 2 <= n:
                    out.append(f"{key}={payload[i + 1]}")
                    i += 2
                elif vt in (0x05, 0x06):
                    i += 1
                else:
                    i += 1
        elif t in (0x05, 0x06):
            continue
        else:
            break
    return out


class _ChunkState:
    def __init__(self):
        self.ts = 0
        self.length = 0
        self.mtype = 0
        self.sid = 0
        self.got = bytearray()


class RtmpTestServer:
    """One-shot RTMP ingest server bound to 127.0.0.1 on an ephemeral port."""

    def __init__(self, reject_publish: str | None = None, reject_connect: bool = False):
        self.reject_publish = reject_publish
        self.reject_connect = reject_connect
        self.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        self.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        self.sock.bind(("127.0.0.1", 0))
        self.sock.listen(4)
        self.port = self.sock.getsockname()[1]
        self.commands = []
        self.app = None
        self.stream_key = None
        self.video_messages = 0
        self.audio_messages = 0
        self.video_bytes = 0
        self.seq_header = None
        self.flv_tags = bytearray()
        self.flv_path = None
        self.closed = threading.Event()
        self.ready = threading.Event()
        self.error = None
        self._stop = threading.Event()
        self.thread = threading.Thread(target=self._run, daemon=True)

    # ------------------------------------------------------------------ #
    def start(self):
        self.thread.start()
        return self.port

    def stop(self, timeout=10.0):
        self._stop.set()
        try:
            self.sock.close()
        except OSError:
            pass
        self.thread.join(timeout)
        if self.flv_path and self.seq_header is not None:
            hdr = b"FLV\x01\x01\x00\x00\x00\x09" + b"\x00\x00\x00\x00"
            try:
                with open(self.flv_path, "wb") as f:
                    f.write(hdr + bytes(self.flv_tags))
            except OSError:
                pass

    # ------------------------------------------------------------------ #
    def _run(self):
        try:
            self.sock.settimeout(15.0)
            conn, _ = self.sock.accept()
            conn.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
            self._serve(conn)
        except Exception as exc:  # noqa: BLE001 - surfaced to assertions
            if not self._stop.is_set():
                self.error = repr(exc)
        finally:
            self.closed.set()

    def _recv_exact(self, conn, n):
        buf = b""
        while len(buf) < n:
            chunk = conn.recv(n - len(buf))
            if not chunk:
                raise ConnectionError("client closed")
            buf += chunk
        return buf

    def _send_message(self, conn, csid, mtype, sid, ts, payload):
        header = bytes([csid & 0x3F])
        header += struct.pack(">I", ts & 0xFFFFFF)[1:]
        header += struct.pack(">I", len(payload) & 0xFFFFFF)[1:]
        header += bytes([mtype])
        header += struct.pack("<I", sid)
        conn.sendall(header)
        sent = 0
        chunk = self.out_chunk
        while sent < len(payload):
            part = payload[sent:sent + chunk]
            conn.sendall(part)
            sent += len(part)
            if sent < len(payload):
                conn.sendall(bytes([0xC0 | (csid & 0x3F)]))

    def _serve(self, conn):
        # handshake
        c0 = self._recv_exact(conn, 1)
        if c0 != b"\x03":
            raise ValueError("bad C0")
        c1 = self._recv_exact(conn, 1536)
        s1 = b"\x00\x00\x00\x00" + b"\x00\x00\x00\x00" + bytes((i * 37) & 0xFF for i in range(1528))
        s2 = c1
        conn.sendall(b"\x03" + s1 + s2)
        c2 = self._recv_exact(conn, 1536)
        if c2 != s1:
            raise ValueError("C2 does not echo S1")

        self.out_chunk = 128
        self.in_chunk = 128
        self.ready.set()
        states = {}

        while not self._stop.is_set():
            try:
                b0 = self._recv_exact(conn, 1)
            except (ConnectionError, TimeoutError):
                break
            b0 = b0[0]
            fmt = (b0 >> 6) & 3
            csid = b0 & 0x3F
            if csid == 0:
                csid = 64 + self._recv_exact(conn, 1)[0]
            elif csid == 1:
                e = self._recv_exact(conn, 2)
                csid = 64 + e[0] + 256 * e[1]
            st = states.setdefault(csid, _ChunkState())
            if fmt == 0:
                m = self._recv_exact(conn, 11)
                st.ts = int.from_bytes(m[0:3], "big")
                st.length = int.from_bytes(m[3:6], "big")
                st.mtype = m[6]
                st.sid = struct.unpack("<I", m[7:11])[0]
                st.got = bytearray()
            elif fmt == 1:
                m = self._recv_exact(conn, 7)
                st.ts += int.from_bytes(m[0:3], "big")
                st.length = int.from_bytes(m[3:6], "big")
                st.mtype = m[6]
                st.got = bytearray()
            elif fmt == 2:
                m = self._recv_exact(conn, 3)
                st.ts += int.from_bytes(m[0:3], "big")
                st.got = bytearray()
            # fmt 3 continues the current message
            if st.length == 0:
                continue
            want = min(self.in_chunk, st.length - len(st.got))
            if want > 0:
                st.got += self._recv_exact(conn, want)
            if len(st.got) < st.length:
                continue
            payload = bytes(st.got)
            st.got = bytearray()
            mtype = st.mtype
            ts = st.ts
            sid = st.sid
            if mtype == 1 and len(payload) >= 4:
                self.in_chunk = struct.unpack(">I", payload[:4])[0]
            elif mtype in (20, 17):
                skip = 1 if mtype == 17 else 0
                self._on_command(conn, payload[skip:], sid, ts)
            elif mtype == 9:
                self._on_video(payload, ts)
            elif mtype == 8:
                self.audio_messages += 1
        try:
            conn.close()
        except OSError:
            pass

    def _on_video(self, payload, ts):
        self.video_messages += 1
        self.video_bytes += len(payload)
        if len(payload) >= 5 and payload[1] == 0x00:
            self.seq_header = payload[:]
        tag = bytes([9]) + len(payload).to_bytes(3, "big") + (ts & 0xFFFFFF).to_bytes(3, "big")
        tag += bytes([(ts >> 24) & 0xFF]) + b"\x00\x00\x00" + payload
        tag += struct.pack(">I", 11 + len(payload))
        self.flv_tags += tag

    def _on_command(self, conn, payload, sid, ts):
        vals = amf_decode_strings(payload)
        if not vals:
            return
        name = vals[0]
        self.commands.append(name)
        if name == "connect":
            for v in vals:
                if isinstance(v, str) and v.startswith("app="):
                    self.app = v.split("=", 1)[1]
            # window ack size + set peer bandwidth + set chunk size
            self._send_message(conn, 2, 5, 0, 0, struct.pack(">I", 2500000))
            self._send_message(conn, 2, 6, 0, 0, struct.pack(">IB", 2500000, 2))
            self._send_message(conn, 2, 1, 0, 0, struct.pack(">I", 4096))
            self.out_chunk = 4096
            if self.reject_connect:
                body = amf_string("_result") + amf_number(1) + amf_null()
                body += amf_object([("level", amf_string("error")),
                                    ("code", amf_string("NetConnection.Connect.Rejected")),
                                    ("description", amf_string("test server rejects connections"))])
                self._send_message(conn, 3, 20, 0, 0, body)
                return
            body = amf_string("_result") + amf_number(1)
            body += amf_object([("fmsVer", amf_string("COBS-TEST/1.0")), ("capabilities", amf_number(31))])
            body += amf_object([("level", amf_string("status")),
                                ("code", amf_string("NetConnection.Connect.Success")),
                                ("description", amf_string("Connection succeeded."))])
            self._send_message(conn, 3, 20, 0, 0, body)
        elif name == "createStream":
            body = amf_string("_result") + amf_number(4) + amf_null() + amf_number(1)
            self._send_message(conn, 3, 20, 0, 0, body)
        elif name == "publish":
            strings = [v for v in vals if isinstance(v, str)]
            self.stream_key = strings[1] if len(strings) >= 2 else None
            if self.reject_publish:
                code = self.reject_publish
                level = "error"
            else:
                code = "NetStream.Publish.Start"
                level = "status"
            body = amf_string("onStatus") + amf_number(0) + amf_null()
            body += amf_object([("level", amf_string(level)),
                                ("code", amf_string(code)),
                                ("description", amf_string("cobs test server"))])
            self._send_message(conn, 3, 20, 1, 0, body)
        elif name in ("releaseStream", "FCPublish"):
            self._send_message(conn, 3, 20, 0, 0,
                               amf_string("_result") + amf_number(2 if name == "releaseStream" else 3) + amf_null() + amf_null())
        elif name == "deleteStream":
            pass
        elif name == "FCUnpublish":
            pass


def main():
    """Standalone ingest server:  python3 tests/cobs/rtmp_server.py [port] [out.flv]"""
    import sys

    port = int(sys.argv[1]) if len(sys.argv) > 1 else 1935
    out = sys.argv[2] if len(sys.argv) > 2 else "cobs-ingest.flv"
    srv = RtmpTestServer()
    srv.sock.close()
    srv.sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.sock.bind(("127.0.0.1", port))
    srv.sock.listen(4)
    srv.port = port
    srv.flv_path = out
    srv.thread = threading.Thread(target=srv._run, daemon=True)
    srv.start()
    print(f"rtmp ingest listening on rtmp://127.0.0.1:{port}/live -> {out}", flush=True)
    try:
        srv.closed.wait()
    except KeyboardInterrupt:
        pass
    srv.stop()
    print(f"session: app={srv.app} key={srv.stream_key} commands={srv.commands}")
    print(f"video messages={srv.video_messages} bytes={srv.video_bytes} -> {out}")


if __name__ == "__main__":
    main()
