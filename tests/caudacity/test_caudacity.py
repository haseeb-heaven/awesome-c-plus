"""End-to-end tests for caudacity (Modern C+ audio editor).

Covers the CLI edit chain, WAV/AIFF codecs, MP3 decoding, DSP correctness on
known signals, undo/redo, recording/playback through the null backend,
negative/malformed inputs, and the SDL3 GUI (headless script mode + real
window screenshot).

Run:  python3 -m unittest tests/caudacity/test_caudacity.py -v
Env:  CAUDACITY_SKIP_BUILD=1 skips the (slow) C+ rebuild.
"""
import array
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
import wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
PROJECT = ROOT / "apps" / "caudacity"
BIN = PROJECT / "bin" / "caudacity"
def _dist_name():
    import platform
    if sys.platform == "darwin":
        arch = "x86_64" if platform.machine() == "x86_64" else "arm64"
        return f"caudacity-macos-{arch}"
    arch = "aarch64" if platform.machine() in ("aarch64", "arm64") else "x86_64"
    return f"caudacity-linux-{arch}"


DIST = PROJECT / "dist" / _dist_name()


def setUpModule():
    if os.environ.get("CAUDACITY_SKIP_BUILD") == "1" and BIN.exists():
        return
    if not BIN.exists() or os.environ.get("CAUDACITY_REBUILD") == "1":
        res = subprocess.run(["bash", str(PROJECT / "build.sh")], capture_output=True, text=True)
        if res.returncode != 0:
            raise RuntimeError(f"build.sh failed:\n{res.stdout[-3000:]}\n{res.stderr[-3000:]}")


# --------------------------------------------------------------------------
# helpers
# --------------------------------------------------------------------------

def run(args, env=None, timeout=120, input_bytes=None):
    e = dict(os.environ)
    if env:
        e.update(env)
    return subprocess.run([str(BIN)] + [str(a) for a in args], capture_output=True,
                          text=True, timeout=timeout, env=e)


def sine(n, freq, rate, amp=0.5, phase=0.0):
    return [amp * math.sin(2 * math.pi * freq * i / rate + phase) for i in range(n)]


def mix(*signals):
    n = len(signals[0])
    return [sum(s[i] for s in signals) for i in range(n)]


def goertzel_amp(samples, freq, rate):
    n = len(samples)
    w = 2 * math.pi * freq / rate
    c = 2 * math.cos(w)
    s0 = s1 = s2 = 0.0
    for x in samples:
        s0 = x + c * s1 - s2
        s2 = s1
        s1 = s0
    real = s1 - s2 * math.cos(w)
    imag = s2 * math.sin(w)
    return 2.0 * math.hypot(real, imag) / n


def write_wav(path, samples, rate, channels=1, bits=16, float_fmt=False, extensible=False):
    """Write an interleaved float sample list as a WAV file (any depth)."""
    assert len(samples) % channels == 0
    frames = len(samples) // channels
    if float_fmt:
        payload = struct.pack("<%df" % len(samples), *samples)
        tag, bits = 3, 32
        block = channels * 4
    elif bits == 8:
        payload = bytes(max(0, min(255, int(round(s * 128 + 128)))) for s in samples)
        tag = 1
        block = channels
    elif bits == 16:
        payload = struct.pack("<%dh" % len(samples), *[max(-32768, min(32767, int(round(s * 32767)))) for s in samples])
        tag, block = 1, channels * 2
    elif bits == 24:
        buf = bytearray()
        for s in samples:
            v = max(-8388608, min(8388607, int(round(s * 8388607))))
            buf += struct.pack("<i", v)[:3]
        payload = bytes(buf)
        tag, block = 1, channels * 3
    elif bits == 32:
        payload = struct.pack("<%di" % len(samples), *[max(-2**31, min(2**31 - 1, int(round(s * 2147483647)))) for s in samples])
        tag, block = 1, channels * 4
    else:
        raise ValueError(bits)
    if extensible:
        fmt = struct.pack("<HHIIHH", 0xFFFE, channels, rate, rate * block, block, bits)
        fmt += struct.pack("<HHI", 22, bits, 3)
        fmt += struct.pack("<H", tag) + b"\x00\x00\x00\x00\x10\x00\x80\x00\x00\xaa\x00\x38\x9b\x71"
        fmt_chunk = b"fmt " + struct.pack("<I", len(fmt)) + fmt
    else:
        fmt = struct.pack("<HHIIHH", tag, channels, rate, rate * block, block, bits)
        fmt_chunk = b"fmt " + struct.pack("<I", 16) + fmt
    data_chunk = b"data" + struct.pack("<I", len(payload)) + payload
    if len(payload) & 1:
        data_chunk += b"\x00"
    body = b"WAVE" + fmt_chunk + data_chunk
    Path(path).write_bytes(b"RIFF" + struct.pack("<I", len(body)) + body)


def read_wav(path):
    """Return (tag, channels, rate, bits, samples[float])."""
    b = Path(path).read_bytes()
    assert b[:4] == b"RIFF" and b[8:12] == b"WAVE", "not RIFF/WAVE"
    pos = 12
    fmt = None
    data = None
    while pos + 8 <= len(b):
        cid = b[pos:pos + 4]
        sz = struct.unpack("<I", b[pos + 4:pos + 8])[0]
        body = pos + 8
        if cid == b"fmt ":
            tag, ch, rate, _, align, bits = struct.unpack("<HHIIHH", b[body:body + 16])
            if tag == 0xFFFE:
                tag = struct.unpack("<H", b[body + 24:body + 26])[0]
            fmt = (tag, ch, rate, bits)
        elif cid == b"data":
            data = b[body:body + sz]
        pos = body + sz + (sz & 1)
    assert fmt is not None and data is not None, "missing fmt/data"
    tag, ch, rate, bits = fmt
    n = len(data) // (bits // 8)
    if tag == 3:
        samples = list(struct.unpack("<%df" % n, data[:n * 4]))
    elif bits == 8:
        samples = [(x - 128) / 128.0 for x in data[:n]]
    elif bits == 16:
        samples = [x / 32768.0 for x in struct.unpack("<%dh" % n, data[:n * 2])]
    elif bits == 24:
        samples = []
        for i in range(n):
            v = int.from_bytes(data[i * 3:i * 3 + 3], "little", signed=False)
            if v & 0x800000:
                v -= 0x1000000
            samples.append(v / 8388608.0)
    elif bits == 32:
        samples = [x / 2147483648.0 for x in struct.unpack("<%di" % n, data[:n * 4])]
    else:
        raise ValueError(f"unsupported bits {bits}")
    return tag, ch, rate, bits, samples


def read_aiff(path):
    """Return (aifc, comp, channels, rate, bits, frames, samples)."""
    b = Path(path).read_bytes()
    assert b[:4] == b"FORM" and b[8:12] in (b"AIFF", b"AIFC")
    aifc = b[8:12] == b"AIFC"
    pos = 12
    comm = ssnd = None
    while pos + 8 <= len(b):
        cid = b[pos:pos + 4]
        sz = struct.unpack(">I", b[pos + 4:pos + 8])[0]
        body = pos + 8
        if cid == b"COMM":
            channels, frames, bits = struct.unpack(">HIH", b[body:body + 8])
            exp = struct.unpack(">H", b[body + 8:body + 10])[0] & 0x7FFF
            mant = int.from_bytes(b[body + 10:body + 18], "big")
            rate = mant * 2.0 ** (exp - 16383 - 63)
            comp = b[body + 18:body + 22].decode("ascii") if aifc else "NONE"
            comm = (channels, frames, bits, rate, comp)
        elif cid == b"SSND":
            off = struct.unpack(">I", b[body:body + 4])[0]
            ssnd = b[body + 8 + off:body + sz]
        pos = body + sz + (sz & 1)
    assert comm and ssnd is not None
    channels, frames, bits, rate, comp = comm
    n = frames * channels
    if comp == "sowt":
        if bits == 16:
            samples = [x / 32768.0 for x in struct.unpack("<%dh" % n, ssnd[:n * 2])]
        else:
            raise ValueError("sowt only 16-bit in helper")
    elif bits == 16:
        samples = [x / 32768.0 for x in struct.unpack(">%dh" % n, ssnd[:n * 2])]
    elif bits == 24:
        samples = []
        for i in range(n):
            v = int.from_bytes(ssnd[i * 3:i * 3 + 3], "big", signed=False)
            if v & 0x800000:
                v -= 0x1000000
            samples.append(v / 8388608.0)
    else:
        raise ValueError(f"bits {bits}")
    return aifc, comp, channels, int(round(rate)), bits, frames, samples


def frames_info(path):
    """Run `caudacity info` and parse key: value lines."""
    r = run(["info", path])
    assert r.returncode == 0, r.stderr
    out = {}
    for line in r.stdout.splitlines():
        if ": " in line:
            k, v = line.split(": ", 1)
            out[k.strip()] = v.strip()
    return out


def peak(samples):
    return max((abs(x) for x in samples), default=0.0)


def rms(samples):
    if not samples:
        return 0.0
    return math.sqrt(sum(x * x for x in samples) / len(samples))


class TempDirCase(unittest.TestCase):
    def setUp(self):
        self.tmp = Path(tempfile.mkdtemp(prefix="caudacity_test_"))

    def tearDown(self):
        shutil.rmtree(self.tmp, ignore_errors=True)

    def path(self, name):
        return self.tmp / name

    def wav(self, name, samples, rate=44100, channels=1, bits=16):
        p = self.path(name)
        write_wav(p, samples, rate, channels, bits)
        return p


# --------------------------------------------------------------------------
# 1. CLI basics
# --------------------------------------------------------------------------

class TestCliBasics(TempDirCase):
    def test_binary_and_release(self):
        self.assertTrue(BIN.exists(), f"missing {BIN}")
        self.assertGreater(BIN.stat().st_size, 100_000)
        self.assertTrue(DIST.exists(), f"missing {DIST}")
        self.assertEqual(BIN.read_bytes(), DIST.read_bytes(), "dist binary differs from bin")

    def test_help(self):
        r = run(["--help"])
        self.assertEqual(r.returncode, 0)
        for token in ["Usage:", "--normalize", "--fade", "--eq", "gui", "--selftest", "--bench", "WAV", "AIFF", "MP3"]:
            self.assertIn(token, r.stdout)

    def test_version(self):
        r = run(["--version"])
        self.assertEqual(r.returncode, 0)
        self.assertIn("caudacity 0.1.0", r.stdout)
        self.assertIn("C+", r.stdout)

    def test_selftest(self):
        r = run(["--selftest"], timeout=180)
        self.assertEqual(r.returncode, 0, r.stdout[-3000:] + r.stderr[-2000:])
        lines = [l for l in r.stdout.splitlines() if l.startswith("ok ") or l.startswith("FAIL ")]
        self.assertGreaterEqual(len(lines), 40, "selftest should cover 40+ checks")
        self.assertFalse([l for l in lines if l.startswith("FAIL")], "\n".join(lines))
        summary = [l for l in r.stdout.splitlines() if l.startswith("SELFTEST ")]
        self.assertTrue(summary, "missing SELFTEST summary")
        self.assertIn("PASS", summary[-1])
        passed, total = summary[-1].split()[-1].split("/")
        self.assertEqual(passed, total)

    def test_no_args(self):
        r = run([])
        self.assertEqual(r.returncode, 2)
        self.assertIn("Usage:", r.stderr)

    def test_unknown_option(self):
        r = run(["--frobnicate"])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("unknown option", r.stderr)

    def test_unknown_operation(self):
        src = self.wav("in.wav", sine(1000, 440, 44100))
        out = self.path("out.wav")
        r = run([src, "--frobnicate", "1", "-o", out])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("unknown operation", r.stderr)
        self.assertFalse(out.exists())

    def test_missing_output(self):
        src = self.wav("in.wav", sine(1000, 440, 44100))
        r = run([src, "--amplify", "3"])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("no output path", r.stderr)


# --------------------------------------------------------------------------
# 2. Formats
# --------------------------------------------------------------------------

class TestFormats(TempDirCase):
    def make_stereo(self, name="stereo.wav", n=4410, rate=44100):
        left = sine(n, 440, rate, 0.5)
        right = sine(n, 880, rate, 0.25)
        inter = [v for pair in zip(left, right) for v in pair]
        return self.wav(name, inter, rate, channels=2)

    def test_wav16_roundtrip(self):
        src = self.wav("in.wav", sine(4410, 440, 44100, 0.6))
        out = self.path("out.wav")
        r = run([src, "--amplify", "0", "-o", out])
        self.assertEqual(r.returncode, 0, r.stderr)
        tag, ch, rate, bits, sam = read_wav(out)
        self.assertEqual((tag, ch, rate, bits), (1, 1, 44100, 16))
        self.assertEqual(len(sam), 4410)
        orig = read_wav(src)[4]
        self.assertLess(max(abs(a - b) for a, b in zip(sam, orig)), 1e-4)

    def test_wav24_export(self):
        src = self.wav("in.wav", sine(2205, 1000, 44100, 0.7))
        out = self.path("out24.wav")
        self.assertEqual(run([src, "-f", "wav24", "-o", out]).returncode, 0)
        tag, ch, rate, bits, sam = read_wav(out)
        self.assertEqual((tag, bits), (1, 24))
        orig = read_wav(src)[4]
        self.assertLess(max(abs(a - b) for a, b in zip(sam, orig)), 1e-4)
        self.assertAlmostEqual(peak(sam), 0.7, places=3)

    def test_wav32f_export(self):
        src = self.wav("in.wav", sine(2205, 1000, 44100, 0.7))
        out = self.path("out32f.wav")
        self.assertEqual(run([src, "-f", "wav32f", "-o", out]).returncode, 0)
        tag, ch, rate, bits, sam = read_wav(out)
        self.assertEqual((tag, bits), (3, 32))
        orig = read_wav(src)[4]
        self.assertLess(max(abs(a - b) for a, b in zip(sam, orig)), 1e-6)

    def test_wav32_export(self):
        src = self.wav("in.wav", sine(2205, 1000, 44100, 0.7))
        out = self.path("out32.wav")
        self.assertEqual(run([src, "-f", "wav32", "-o", out]).returncode, 0)
        tag, ch, rate, bits, sam = read_wav(out)
        self.assertEqual((tag, bits), (1, 32))
        orig = read_wav(src)[4]
        self.assertLess(max(abs(a - b) for a, b in zip(sam, orig)), 1e-6)

    def test_read_8bit(self):
        p = self.path("8bit.wav")
        write_wav(p, [0.0, 0.5, -0.5, 1.0], 8000, 1, bits=8)
        out = self.path("o.wav")
        r = run([p, "-o", out, "-f", "wav32f"])
        self.assertEqual(r.returncode, 0, r.stderr)
        sam = read_wav(out)[4]
        self.assertEqual(len(sam), 4)
        self.assertAlmostEqual(sam[0], 0.0, places=3)
        self.assertAlmostEqual(sam[1], 0.5, places=2)
        self.assertAlmostEqual(sam[2], -0.5, places=2)

    def test_read_extensible_and_float(self):
        p = self.path("ext.wav")
        write_wav(p, sine(200, 300, 8000, 0.4), 8000, 1, bits=16, extensible=True)
        info = frames_info(p)
        self.assertIn("extensible", info["format"].lower())
        self.assertEqual(info["channels"], "1")
        self.assertEqual(info["frames"], "200")
        pf = self.path("flt.wav")
        write_wav(pf, sine(200, 300, 48000, 0.4), 48000, 1, float_fmt=True)
        info2 = frames_info(pf)
        self.assertIn("float", info2["format"].lower())
        self.assertEqual(info2["sample_rate"], "48000")

    def test_aiff_roundtrip(self):
        src = self.wav("in.wav", sine(4410, 440, 44100, 0.5))
        aiff = self.path("out.aiff")
        r = run([src, "-f", "aiff16", "-o", aiff])
        self.assertEqual(r.returncode, 0, r.stderr)
        aifc, comp, ch, rate, bits, frames, sam = read_aiff(aiff)
        self.assertEqual((aifc, ch, rate, bits, frames), (False, 1, 44100, 16, 4410))
        orig = read_wav(src)[4]
        self.assertLess(max(abs(a - b) for a, b in zip(sam, orig)), 2e-4)
        back = self.path("back.wav")
        r = run([aiff, "-o", back])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(read_wav(back)[2], 44100)
        self.assertLess(max(abs(a - b) for a, b in zip(read_wav(back)[4], orig)), 2e-4)

    def test_aiff24_roundtrip(self):
        src = self.wav("in.wav", sine(2205, 500, 44100, 0.8))
        aiff = self.path("out24.aiff")
        r = run([src, "-f", "aiff24", "-o", aiff])
        self.assertEqual(r.returncode, 0, r.stderr)
        aifc, comp, ch, rate, bits, frames, sam = read_aiff(aiff)
        self.assertEqual((bits, frames), (24, 2205))
        orig = read_wav(src)[4]
        self.assertLess(max(abs(a - b) for a, b in zip(sam, orig)), 1e-4)

    def test_aiff_sowt_aifc_read(self):
        # 22050 Hz, mono, 16-bit little-endian ('sowt')
        frames = 4
        data = struct.pack("<4h", 0, 16384, -16384, 8192)
        comm = struct.pack(">HIH", 1, frames, 16) + bytes([0x40, 0x0D, 0xAC, 0x44, 0, 0, 0, 0, 0, 0]) + b"sowt"
        chunks = b"AIFC" + b"COMM" + struct.pack(">I", len(comm)) + comm
        ssnd = struct.pack(">II", 0, 0) + data
        chunks += b"SSND" + struct.pack(">I", len(ssnd)) + ssnd
        p = self.path("sowt.aifc")
        p.write_bytes(b"FORM" + struct.pack(">I", len(chunks)) + chunks)
        out = self.path("o.wav")
        r = run([p, "-o", out, "-f", "wav32f"])
        self.assertEqual(r.returncode, 0, r.stderr)
        sam = read_wav(out)[4]
        self.assertEqual(len(sam), 4)
        self.assertAlmostEqual(sam[1], 0.5, places=4)
        self.assertAlmostEqual(sam[2], -0.5, places=4)
        info = frames_info(p)
        self.assertEqual(info["sample_rate"], "22050")
        self.assertIn("AIFC", info["format"])

    def test_channels_conversion(self):
        stereo = self.make_stereo("st.wav", n=1000)
        mono = self.path("mono.wav")
        self.assertEqual(run([stereo, "--channels", "1", "-o", mono]).returncode, 0)
        tag, ch, rate, bits, sam = read_wav(mono)
        self.assertEqual(ch, 1)
        self.assertEqual(len(sam), 1000)
        l = read_wav(stereo)[4]
        self.assertAlmostEqual(sam[0], (l[0] + l[1]) / 2, places=3)
        again = self.path("stereo2.wav")
        self.assertEqual(run([mono, "--channels", "2", "-o", again]).returncode, 0)
        st2 = read_wav(again)[4]
        self.assertEqual(len(st2), 2000)
        self.assertAlmostEqual(st2[0], st2[1], places=4)

    def test_info_measurements(self):
        n = 44100
        p = self.wav("tone.wav", sine(n, 1000, 44100, 0.5))
        info = frames_info(p)
        self.assertEqual(info["channels"], "1")
        self.assertEqual(info["sample_rate"], "44100")
        self.assertEqual(info["frames"], "44100")
        self.assertAlmostEqual(float(info["duration"]), 1.0, places=4)
        self.assertAlmostEqual(float(info["peak_db"]), -6.02, places=1)
        self.assertAlmostEqual(float(info["rms_db"]), -9.03, places=1)
        self.assertIn("WAV PCM 16-bit", info["format"])

    @unittest.skipUnless(shutil.which("ffmpeg"), "ffmpeg is needed to synthesise the MP3 fixture")
    def test_mp3_decode(self):
        src = self.wav("tone.wav", sine(44100, 440, 44100, 0.5))
        mp3 = self.path("tone.mp3")
        r = subprocess.run(["ffmpeg", "-y", "-loglevel", "error", "-i", str(src), "-codec:a", "libmp3lame",
                            "-b:a", "128k", str(mp3)], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)
        info = frames_info(mp3)
        self.assertEqual(info["channels"], "1")
        self.assertEqual(info["sample_rate"], "44100")
        self.assertGreater(int(info["frames"]), 40000)
        self.assertIn("decoder", info["format"])
        out = self.path("decoded.wav")
        r = run([mp3, "--normalize", "-1", "-o", out])
        self.assertEqual(r.returncode, 0, r.stderr)
        sam = read_wav(out)[4]
        self.assertGreater(len(sam), 40000)
        self.assertAlmostEqual(peak(sam), 10 ** (-1 / 20), places=2)
        seg = sam[4410:4410 + 8192]
        self.assertGreater(goertzel_amp(seg, 440, 44100), 10 * goertzel_amp(seg, 1000, 44100))


# --------------------------------------------------------------------------
# 3. DSP through the CLI
# --------------------------------------------------------------------------

class TestDsp(TempDirCase):
    def test_amplify_and_gain(self):
        src = self.wav("in.wav", sine(2205, 440, 44100, 0.25))
        out = self.path("out.wav")
        self.assertEqual(run([src, "--amplify", "6", "-o", out, "-f", "wav32f"]).returncode, 0)
        sam = read_wav(out)[4]
        self.assertAlmostEqual(peak(sam), 0.25 * 10 ** (6 / 20), places=3)
        out2 = self.path("out2.wav")
        self.assertEqual(run([src, "--gain", "-6", "-o", out2, "-f", "wav32f"]).returncode, 0)
        self.assertAlmostEqual(peak(read_wav(out2)[4]), 0.125, places=3)

    def test_normalize(self):
        src = self.wav("in.wav", sine(2205, 440, 44100, 0.25))
        out = self.path("out.wav")
        self.assertEqual(run([src, "--normalize", "-o", out, "-f", "wav32f"]).returncode, 0)
        self.assertAlmostEqual(peak(read_wav(out)[4]), 10 ** (-1 / 20), places=3)
        out2 = self.path("out2.wav")
        self.assertEqual(run([src, "--normalize", "-3", "-o", out2, "-f", "wav32f"]).returncode, 0)
        self.assertAlmostEqual(peak(read_wav(out2)[4]), 10 ** (-3 / 20), places=3)

    def test_fade_in_out(self):
        const = [0.5] * 1000
        src = self.wav("dc.wav", const)
        fi = self.path("fi.wav")
        self.assertEqual(run([src, "--fade", "in", "0.01", "-o", fi, "-f", "wav32f"]).returncode, 0)
        s = read_wav(fi)[4]
        self.assertAlmostEqual(s[0], 0.0, places=6)
        self.assertLess(s[220], s[441])
        self.assertAlmostEqual(s[999], 0.5, places=5)
        fo = self.path("fo.wav")
        self.assertEqual(run([src, "--fade", "out", "0.01", "-o", fo, "-f", "wav32f"]).returncode, 0)
        s2 = read_wav(fo)[4]
        self.assertAlmostEqual(s2[999], 0.0, places=6)
        self.assertGreater(s2[441], s2[800])
        self.assertAlmostEqual(s2[0], 0.5, places=5)

    def test_silence_range(self):
        src = self.wav("in.wav", sine(4410, 440, 44100, 0.5))
        out = self.path("out.wav")
        r = run([src, "--silence", "0.05", "0.08", "-o", out, "-f", "wav32f"])
        self.assertEqual(r.returncode, 0, r.stderr)
        s = read_wav(out)[4]
        self.assertEqual(peak(s[2205:3528]), 0.0)
        self.assertGreater(peak(s[:2205]), 0.1)
        self.assertGreater(peak(s[3530:]), 0.1)

    def test_reverse(self):
        src = self.wav("in.wav", sine(1000, 440, 44100, 0.5))
        out = self.path("out.wav")
        r = run([src, "--reverse", "-o", out])
        self.assertEqual(r.returncode, 0, r.stderr)
        a = read_wav(src)[4]
        b = read_wav(out)[4]
        self.assertLess(max(abs(x - y) for x, y in zip(a, reversed(b))), 1e-4)

    def test_reverse_range(self):
        data = [i / 1000.0 for i in range(100)]
        src = self.wav("ramp.wav", data, rate=1000, bits=32)
        out = self.path("out.wav")
        r = run([src, "--reverse", "0.01", "0.03", "-o", out])
        self.assertEqual(r.returncode, 0, r.stderr)
        s = read_wav(out)[4]
        self.assertAlmostEqual(s[0], 0.0, places=5)
        self.assertAlmostEqual(s[10], 0.029, places=4)
        self.assertAlmostEqual(s[29], 0.01, places=4)
        self.assertAlmostEqual(s[30], 0.03, places=4)
        self.assertAlmostEqual(s[50], 0.05, places=4)

    def test_cut_trim_copy_paste(self):
        data = [(i % 100) / 100.0 for i in range(400)]
        src = self.wav("ramp.wav", data, rate=1000, bits=32)
        out = self.path("cut.wav")
        r = run([src, "--cut", "0.1", "0.2", "-o", out])
        self.assertEqual(r.returncode, 0, r.stderr)
        s = read_wav(out)[4]
        self.assertEqual(len(s), 300)
        self.assertAlmostEqual(s[99], 0.99, places=4)
        self.assertAlmostEqual(s[100], 0.0, places=4)
        self.assertAlmostEqual(s[101], 0.01, places=4)

        out2 = self.path("trim.wav")
        r = run([src, "--trim", "0.1", "0.2", "-o", out2])
        self.assertEqual(r.returncode, 0, r.stderr)
        s2 = read_wav(out2)[4]
        self.assertEqual(len(s2), 100)
        self.assertAlmostEqual(s2[0], 0.0, places=4)
        self.assertAlmostEqual(s2[1], 0.01, places=4)
        self.assertAlmostEqual(s2[99], 0.99, places=4)

        out3 = self.path("cp.wav")
        r = run([src, "--copy", "0", "0.05", "--paste", "0.15", "-o", out3])
        self.assertEqual(r.returncode, 0, r.stderr)
        s3 = read_wav(out3)[4]
        self.assertEqual(len(s3), 450)
        self.assertAlmostEqual(s3[150], 0.0, places=4)
        self.assertAlmostEqual(s3[199], 0.49, places=4)

        out4 = self.path("paste_end.wav")
        r = run([src, "--copy", "0", "0.05", "--paste", "-o", out4])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(len(read_wav(out4)[4]), 450)

    def test_selection_scoping(self):
        src = self.wav("in.wav", [0.5] * 4000, rate=1000)
        out = self.path("out.wav")
        r = run([src, "--select", "0.5", "1.5", "--amplify", "6", "-o", out, "-f", "wav32f"])
        self.assertEqual(r.returncode, 0, r.stderr)
        s = read_wav(out)[4]
        self.assertAlmostEqual(s[100], 0.5, places=4)
        self.assertAlmostEqual(s[700], 0.5 * 10 ** (6 / 20), places=3)
        self.assertAlmostEqual(s[2000], 0.5, places=4)

    def test_undo_redo(self):
        src = self.wav("in.wav", sine(2205, 440, 44100, 0.25))
        orig = read_wav(src)[4]
        out = self.path("out.wav")
        r = run([src, "--amplify", "6", "--undo", "-o", out])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertLess(max(abs(a - b) for a, b in zip(read_wav(out)[4], orig)), 1e-5)
        out2 = self.path("out2.wav")
        r = run([src, "--amplify", "6", "--undo", "--redo", "-o", out2, "-f", "wav32f"])
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertAlmostEqual(peak(read_wav(out2)[4]), 0.25 * 10 ** (6 / 20), places=3)

    def test_lowpass(self):
        rate = 44100
        n = 22050
        sig = mix(sine(n, 200, rate, 0.3), sine(n, 8000, rate, 0.3))
        src = self.wav("in.wav", sig, rate=rate, bits=32)
        out = self.path("out.wav")
        r = run([src, "--lowpass", "900", "0.7071", "-o", out, "-f", "wav32f"])
        self.assertEqual(r.returncode, 0, r.stderr)
        s = read_wav(out)[4][5000:5000 + 8192]
        low = goertzel_amp(s, 200, rate)
        high = goertzel_amp(s, 8000, rate)
        self.assertAlmostEqual(low, 0.3, delta=0.03)
        self.assertLess(high, 0.3 * 10 ** (-30 / 20))

    def test_highpass(self):
        rate = 44100
        n = 22050
        sig = mix(sine(n, 100, rate, 0.3), sine(n, 5000, rate, 0.3))
        src = self.wav("in.wav", sig, rate=rate, bits=32)
        out = self.path("out.wav")
        r = run([src, "--highpass", "1000", "0.7071", "-o", out, "-f", "wav32f"])
        self.assertEqual(r.returncode, 0, r.stderr)
        s = read_wav(out)[4][5000:5000 + 8192]
        self.assertAlmostEqual(goertzel_amp(s, 5000, rate), 0.3, delta=0.03)
        self.assertLess(goertzel_amp(s, 100, rate), 0.3 * 10 ** (-30 / 20))

    def test_eq_bands(self):
        rate = 44100
        n = 22050
        sig = mix(sine(n, 100, rate, 0.2), sine(n, 1000, rate, 0.2), sine(n, 10000, rate, 0.2))
        src = self.wav("in.wav", sig, rate=rate, bits=32)
        # low shelf +6 dB at 500 Hz
        out = self.path("low.wav")
        self.assertEqual(run([src, "--eq", "low", "500", "6", "-o", out, "-f", "wav32f"]).returncode, 0)
        s = read_wav(out)[4][12000:12000 + 8192]
        self.assertAlmostEqual(20 * math.log10(goertzel_amp(s, 100, rate) / 0.2), 6.0, delta=0.7)
        self.assertAlmostEqual(20 * math.log10(goertzel_amp(s, 10000, rate) / 0.2), 0.0, delta=0.4)
        # high shelf -6 dB at 4 kHz
        out = self.path("high.wav")
        self.assertEqual(run([src, "--eq", "high", "4000", "-6", "-o", out, "-f", "wav32f"]).returncode, 0)
        s = read_wav(out)[4][12000:12000 + 8192]
        self.assertAlmostEqual(20 * math.log10(goertzel_amp(s, 10000, rate) / 0.2), -6.0, delta=0.7)
        self.assertAlmostEqual(20 * math.log10(goertzel_amp(s, 100, rate) / 0.2), 0.0, delta=0.4)
        # peaking +6 dB at 1 kHz
        out = self.path("mid.wav")
        self.assertEqual(run([src, "--eq", "mid", "1000", "6", "1.0", "-o", out, "-f", "wav32f"]).returncode, 0)
        s = read_wav(out)[4][12000:12000 + 8192]
        self.assertAlmostEqual(20 * math.log10(goertzel_amp(s, 1000, rate) / 0.2), 6.0, delta=0.8)
        self.assertAlmostEqual(20 * math.log10(goertzel_amp(s, 100, rate) / 0.2), 0.0, delta=0.4)

    def test_record_and_play_null_backend(self):
        out = self.path("rec.wav")
        env = {"CAUDACITY_AUDIO": "null"}
        r = run(["record", "0.2", "-o", out, "--channels", "1", "--rate", "8000"], env=env, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("recorded", r.stdout)
        tag, ch, rate, bits, sam = read_wav(out)
        self.assertEqual((ch, rate), (1, 8000))
        self.assertGreaterEqual(len(sam), 1500)
        self.assertLessEqual(len(sam), 1800)
        # null backend produces silence
        self.assertEqual(peak(sam), 0.0)
        src = self.wav("tone.wav", sine(800, 440, 8000, 0.3), rate=8000)
        r = run(["play", src, "--from", "0", "--to", "0.05"], env=env, timeout=30)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("played", r.stdout)

    def test_bench(self):
        r = run(["--bench", "--seconds", "2"], timeout=120)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("frames=", r.stdout)
        self.assertIn("bench_done", r.stdout)
        self.assertIn("xRT", r.stdout)
        rows = [l for l in r.stdout.splitlines() if "xRT" in l and "operation" not in l]
        self.assertGreaterEqual(len(rows), 10, "expected 10+ benchmark rows")
        for row in rows:
            self.assertRegex(row, r"\d+\.\d+ ms\s+\d+\.\d+ xRT")


# --------------------------------------------------------------------------
# 4. Negative / robustness
# --------------------------------------------------------------------------

class TestNegative(TempDirCase):
    def test_nonexistent_input(self):
        r = run([self.path("nope.wav"), "-o", self.path("o.wav")])
        self.assertEqual(r.returncode, 1)
        self.assertIn("no such file", r.stderr)

    def test_directory_input(self):
        r = run([self.tmp, "-o", self.path("o.wav")])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("directory", r.stderr)

    def test_empty_file(self):
        p = self.path("empty.mp3")
        p.write_bytes(b"")
        r = run(["info", p])
        self.assertNotEqual(r.returncode, 0)
        self.assertTrue(r.stderr.strip())

    def test_bad_wav_magic(self):
        p = self.path("bad.wav")
        p.write_bytes(b"XXXX" + b"\x00" * 60)
        r = run([p, "-o", self.path("o.wav")])
        self.assertNotEqual(r.returncode, 0)
        self.assertTrue(r.stderr.strip())
        self.assertFalse(self.path("o.wav").exists())

    def test_truncated_wav_never_crashes(self):
        src = self.wav("good.wav", sine(4000, 440, 44100))
        good = src.read_bytes()
        for cut in (12, 20, 30, 40, 43, 47, 100, len(good) - 1):
            p = self.path(f"trunc_{cut}.wav")
            p.write_bytes(good[:cut])
            r = run(["info", p])
            self.assertIn(r.returncode, (0, 1, 2), f"cut={cut}: rc={r.returncode} stderr={r.stderr}")
            self.assertNotIn("Segmentation", r.stderr)

    def test_unsupported_wav_codec(self):
        p = self.path("adpcm.wav")
        fmt = struct.pack("<HHIIHH", 2, 1, 44100, 44100, 1, 4)
        body = b"WAVE" + b"fmt " + struct.pack("<I", 16) + fmt + b"data" + struct.pack("<I", 4) + b"\x00" * 4
        p.write_bytes(b"RIFF" + struct.pack("<I", len(body)) + body)
        r = run(["info", p])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("unsupported", r.stderr.lower())

    def test_bad_aiff(self):
        p = self.path("bad.aiff")
        p.write_bytes(b"FORM" + struct.pack(">I", 40) + b"AIFF" + b"XXXX" + struct.pack(">I", 20) + b"\x00" * 20)
        r = run(["info", p])
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("AIFF", r.stderr)

    def test_malformed_mp3(self):
        p = self.path("noise.mp3")
        p.write_bytes(b"ID3" + bytes(range(200)))
        r = run(["info", p])
        self.assertNotEqual(r.returncode, 0)
        self.assertTrue(r.stderr.strip())

    def test_range_errors(self):
        src = self.wav("in.wav", sine(1000, 440, 44100))
        out = self.path("o.wav")
        cases = [
            ["--trim", "0.5", "100"],
            ["--trim", "0.5", "0.1"],
            ["--cut", "1", "0.2"],
            ["--select", "0", "99"],
            ["--fade", "in", "0"],
            ["--normalize", "3"],
            ["--amplify", "300"],
            ["--amplify", "nan"],
            ["--eq", "mid", "30000", "6"],
            ["--eq", "mid", "1000", "90"],
            ["--eq", "mid", "1000", "6", "0"],
            ["--eq", "sideways", "1000", "6"],
            ["--lowpass", "30000"],
            ["--highpass", "0"],
            ["--channels", "9"],
            ["--channels", "0"],
            ["--paste", "0"],
            ["--format", "mp3"],
            ["--undo"],
            ["--redo"],
            ["--select", "0", "0.01", "--copy", "--paste", "5"],
        ]
        for ops in cases:
            r = run([src] + ops + ["-o", out])
            self.assertNotEqual(r.returncode, 0, f"ops {ops} should fail (stdout={r.stdout!r})")
            self.assertTrue(r.stderr.strip(), f"ops {ops} produced no error message")
            if out.exists():
                out.unlink()

    def test_garbage_random_input(self):
        import random
        rng = random.Random(42)
        p = self.path("random.bin")
        p.write_bytes(bytes(rng.randrange(256) for _ in range(3000)))
        r = run(["info", p])
        self.assertNotEqual(r.returncode, 0)
        self.assertTrue(r.stderr.strip())

    def test_bad_gui_script(self):
        src = self.wav("in.wav", sine(1000, 440, 44100))
        env = {"SDL_VIDEODRIVER": "dummy", "SDL_RENDER_DRIVER": "software"}
        r = run(["gui", src, "--script", "bogus-op 1", "--shot", self.path("s.bmp")], env=env, timeout=60)
        self.assertNotEqual(r.returncode, 0)
        self.assertIn("unknown operation", r.stderr)


# --------------------------------------------------------------------------
# 5. GUI end-to-end
# --------------------------------------------------------------------------

def parse_bmp(path):
    b = Path(path).read_bytes()
    if b[:2] != b"BM":
        raise AssertionError("not a BMP file")
    width, height = struct.unpack("<ii", b[18:26])
    bpp = struct.unpack("<H", b[28:30])[0]
    offset = struct.unpack("<I", b[10:14])[0]
    return width, height, bpp, b[offset:]


def bmp_stats(path):
    width, height, bpp, pix = parse_bmp(path)
    step = max(1, len(pix) // 40000)
    vals = pix[::step]
    distinct = len(set(vals))
    return width, height, bpp, distinct


class TestGui(TempDirCase):
    def test_gui_script_headless_edit_and_screenshot(self):
        n = 22050
        src = self.wav("in.wav", sine(n, 440, 44100, 0.25))
        out = self.path("out.wav")
        shot = self.path("shot.bmp")
        env = {"SDL_VIDEODRIVER": "dummy", "SDL_RENDER_DRIVER": "software"}
        script = f"select 0 0.25; normalize -1.0; fade in 0.05; export {out}"
        r = run(["gui", src, "--script", script, "--shot", shot], env=env, timeout=90)
        self.assertEqual(r.returncode, 0, r.stderr)
        width, height, bpp, distinct = bmp_stats(shot)
        self.assertEqual((width, height), (1200, 760))
        self.assertIn(bpp, (24, 32))
        self.assertGreater(distinct, 8, "screenshot looks blank")
        self.assertTrue(out.exists())
        sam = read_wav(out)[4]
        self.assertEqual(len(sam), n)
        self.assertAlmostEqual(peak(sam), 10 ** (-1 / 20), places=3)
        # first half normalized, second half normalized then fade applies at selection start
        self.assertAlmostEqual(abs(sam[0]), 0.0, places=4)
        self.assertLess(abs(sam[200]), abs(sam[2000]))
        # untouched audio after the selection keeps its original level (0.25)
        self.assertAlmostEqual(peak(sam[12000:]), 0.25, places=3)

    def test_gui_script_record_and_export(self):
        out = self.path("rec.wav")
        shot = self.path("rec.bmp")
        env = {"SDL_VIDEODRIVER": "dummy", "SDL_RENDER_DRIVER": "software", "CAUDACITY_AUDIO": "null"}
        r = run(["gui", "--script", f"record 0.15; export {out}", "--shot", shot], env=env, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        tag, ch, rate, bits, sam = read_wav(out)
        self.assertEqual(ch, 1)
        self.assertEqual(rate, 44100)
        self.assertGreaterEqual(len(sam), 0.15 * 44100 - 1000)
        self.assertLessEqual(len(sam), 0.15 * 44100 + 1000)

    def test_gui_script_cut_undo_redo(self):
        src = self.wav("in.wav", sine(4410, 440, 44100, 0.5))
        out = self.path("undo.wav")
        out2 = self.path("redo.wav")
        env = {"SDL_VIDEODRIVER": "dummy", "SDL_RENDER_DRIVER": "software"}
        script = f"select 0.02 0.04; cut; undo; export {out}"
        r = run(["gui", src, "--script", script, "--shot", self.path("a.bmp")], env=env, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(len(read_wav(out)[4]), 4410)
        script = f"select 0.02 0.04; cut; undo; redo; export {out2}"
        r = run(["gui", src, "--script", script, "--shot", self.path("b.bmp")], env=env, timeout=60)
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(len(read_wav(out2)[4]), 4410 - 882)

    @unittest.skipUnless(sys.platform == "darwin", "real-window GUI test runs on macOS")
    def test_gui_real_window_screenshot(self):
        src = self.wav("in.wav", sine(22050, 440, 44100, 0.3))
        shot = self.path("real.bmp")
        env = {k: v for k, v in os.environ.items() if k not in ("SDL_VIDEODRIVER", "SDL_RENDER_DRIVER")}
        e = dict(os.environ)
        e.pop("SDL_VIDEODRIVER", None)
        e.pop("SDL_RENDER_DRIVER", None)
        r = subprocess.run([str(BIN), "gui", str(src), "--script", "select 0 0.2; normalize -1; reverse",
                            "--shot", str(shot)], capture_output=True, text=True, timeout=90, env=e)
        self.assertEqual(r.returncode, 0, r.stderr)
        width, height, bpp, distinct = bmp_stats(shot)
        self.assertEqual((width, height), (1200, 760))
        self.assertGreater(distinct, 8)


if __name__ == "__main__":
    unittest.main()
