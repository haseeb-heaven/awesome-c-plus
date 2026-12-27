"""Independent MP4 structure checks against a real recording.

These tests parse the produced file byte by byte in pure Python so the muxer
is not only verified by cobs' own inspector.
"""
import shutil
import struct
import sys
from pathlib import Path

import pytest

from cobs_util import parse_boxes, run_json

pytestmark = pytest.mark.skipif(sys.platform != "darwin", reason="cobs is macOS-only (ScreenCaptureKit/AVFoundation)")


def _record(tmp_path, name="m.mp4", *extra):
    out = tmp_path / name
    proc, payload = run_json("record", "-o", out, "--frames", "30", "--fps", "30", "--quiet",
                             "--json", *extra, timeout=180)
    assert proc.returncode == 0, proc.stderr
    assert payload["ok"] is True
    return out, payload


def _child(data, parent, wanted):
    for btype, off, size, payload in parse_boxes(data, parent[3], parent[1] + parent[2]):
        if btype == wanted:
            return (btype, off, size, payload)
    return None


def _children(data, parent):
    return list(parse_boxes(data, parent[3], parent[1] + parent[2]))


def test_mp4_boxes_are_well_formed(tmp_path):
    out, payload = _record(tmp_path)
    data = out.read_bytes()
    top = list(parse_boxes(data))
    types = [b[0] for b in top]
    assert types[0] == "ftyp"
    assert set(types) == {"ftyp", "mdat", "moov"}
    assert sum(b[2] for b in top) == len(data), "boxes must tile the file exactly"

    ftyp = top[0]
    assert data[ftyp[3]:ftyp[3] + 4] == b"isom"
    brands = data[ftyp[3] + 8:ftyp[1] + ftyp[2]]
    for brand in (b"isom", b"iso2", b"avc1", b"mp41"):
        assert brand in brands

    mdat = next(b for b in top if b[0] == "mdat")
    moov = next(b for b in top if b[0] == "moov")
    assert mdat[2] - 8 == payload["bytes"], "mdat payload must equal the sample bytes"

    mvhd = _child(data, moov, "mvhd")
    assert mvhd is not None
    movie_ts, movie_dur = struct.unpack(">II", data[mvhd[3] + 12:mvhd[3] + 20])
    assert movie_ts == 1000 and movie_dur > 0

    trak = _child(data, moov, "trak")
    assert trak is not None
    tkhd = _child(data, trak, "tkhd")
    assert tkhd is not None
    w = struct.unpack(">I", data[tkhd[1] + tkhd[2] - 8:tkhd[1] + tkhd[2] - 4])[0] >> 16
    h = struct.unpack(">I", data[tkhd[1] + tkhd[2] - 4:tkhd[1] + tkhd[2]])[0] >> 16
    assert (w, h) == (payload["width"], payload["height"])

    mdia = _child(data, trak, "mdia")
    mdhd = _child(data, mdia, "mdhd")
    media_ts, media_dur = struct.unpack(">II", data[mdhd[3] + 12:mdhd[3] + 20])
    assert media_ts == 1_000_000
    assert abs(media_dur / 1e6 - payload["duration_s"]) < 0.05

    hdlr = _child(data, mdia, "hdlr")
    assert data[hdlr[3] + 8:hdlr[3] + 12] == b"vide"

    minf = _child(data, mdia, "minf")
    assert _child(data, minf, "vmhd") is not None
    assert _child(data, minf, "dinf") is not None
    stbl = _child(data, minf, "stbl")
    kinds = [b[0] for b in _children(data, stbl)]
    for need in ("stsd", "stts", "stsc", "stsz", "stco"):
        assert need in kinds, kinds

    stsd = _child(data, stbl, "stsd")
    assert struct.unpack(">I", data[stsd[3] + 4:stsd[3] + 8])[0] == 1
    entry_size = struct.unpack(">I", data[stsd[3] + 8:stsd[3] + 12])[0]
    assert data[stsd[3] + 12:stsd[3] + 16] == b"avc1"
    avc1 = ("avc1", stsd[3] + 8, entry_size, stsd[3] + 16)
    assert struct.unpack(">HH", data[avc1[3] + 24:avc1[3] + 28]) == (payload["width"], payload["height"])
    avcc = None
    for btype, off, size, pay in parse_boxes(data, avc1[3] + 78, avc1[1] + avc1[2]):
        if btype == "avcC":
            avcc = (btype, off, size, pay)
    assert avcc is not None
    cfg = data[avcc[3]:avcc[1] + avcc[2]]
    assert cfg[0] == 1
    assert cfg[1] in (0x64, 0x4D, 0x58)  # High / Main / ... profile_idc
    assert cfg[4] & 0x03 == 3  # 4-byte NAL length prefixes
    assert cfg[5] & 0x1F == 1  # one SPS
    sps_len = struct.unpack(">H", cfg[6:8])[0]
    assert 4 <= sps_len <= 64
    assert cfg[8] & 0x1F == 7, "SPS NAL header"
    off = 8 + sps_len
    assert cfg[off] == 1
    pps_len = struct.unpack(">H", cfg[off + 1:off + 3])[0]
    assert 1 <= pps_len <= 16
    assert cfg[off + 3] & 0x1F == 8, "PPS NAL header"

    stsz = _child(data, stbl, "stsz")
    fixed, count = struct.unpack(">II", data[stsz[3] + 4:stsz[3] + 12])
    assert fixed == 0 and count == payload["frames"]
    sizes = list(struct.unpack(f">{count}I", data[stsz[3] + 12:stsz[3] + 12 + 4 * count]))
    assert sum(sizes) == payload["bytes"]
    assert max(sizes) > 1000

    stts = _child(data, stbl, "stts")
    entries = struct.unpack(">I", data[stts[3] + 4:stts[3] + 8])[0]
    total = 0
    for i in range(entries):
        cnt, delta = struct.unpack(">II", data[stts[3] + 8 + 8 * i:stts[3] + 16 + 8 * i])
        total += cnt
        assert delta > 0
    assert total == payload["frames"]

    stss = _child(data, stbl, "stss")
    if stss is not None:
        kcount = struct.unpack(">I", data[stss[3] + 4:stss[3] + 8])[0]
        assert kcount == payload["keyframes"]
        first_sync = struct.unpack(">I", data[stss[3] + 8:stss[3] + 12])[0]
        assert first_sync == 1
    else:
        assert payload["keyframes"] == payload["frames"]

    stco = _child(data, stbl, "stco")
    n_off = struct.unpack(">I", data[stco[3] + 4:stco[3] + 8])[0]
    assert n_off == payload["frames"]
    offsets = struct.unpack(f">{n_off}I", data[stco[3] + 8:stco[3] + 8 + 4 * n_off])
    assert offsets[0] == mdat[1] + 8
    expect = offsets[0]
    for off_i, sz in zip(offsets, sizes):
        assert off_i == expect
        # each sample starts with a length prefix that fits inside it
        nal = struct.unpack(">I", data[off_i:off_i + 4])[0]
        assert 1 <= nal <= sz - 4
        expect += sz
    assert expect == mdat[1] + mdat[2], "samples must fill mdat exactly"


def test_faststart_layout_preserves_offsets(tmp_path):
    out, payload = _record(tmp_path, "f.mp4", "--faststart")
    data = out.read_bytes()
    top = list(parse_boxes(data))
    types = [b[0] for b in top]
    assert types == ["ftyp", "moov", "mdat"]
    mdat = top[2]
    moov = top[1]
    stbl = None
    for btype, off, size, pay in parse_boxes(data, moov[3], moov[1] + moov[2]):
        pass
    # locate stco by walking moov recursively
    def find_box(start, end, name):
        for btype, off, size, pay in parse_boxes(data, start, end):
            if btype == name:
                return (off, size, pay)
            found = find_box(pay, off + size, name)
            if found:
                return found
        return None

    stco = find_box(moov[3], moov[1] + moov[2], "stco")
    assert stco is not None
    n_off = struct.unpack(">I", data[stco[2] + 4:stco[2] + 8])[0]
    offsets = struct.unpack(f">{n_off}I", data[stco[2] + 8:stco[2] + 8 + 4 * n_off])
    assert offsets[0] == mdat[1] + 8
    assert offsets[-1] < mdat[1] + mdat[2]


def test_inspect_matches_independent_parser(tmp_path):
    out, payload = _record(tmp_path, "i.mp4")
    proc, info = run_json("inspect", out, "--json")
    assert proc.returncode == 0
    assert info["validation_ok"] is True
    assert info["samples"] == payload["frames"]
    assert info["sample_bytes"] == payload["bytes"]
    assert info["mdat_offset"] > 0
    assert info["mdat_size"] == payload["bytes"] + 8
    track_duration = payload["duration_s"] + 1.0 / payload["fps"]
    assert abs(info["duration_s"] - track_duration) < 0.02
    assert abs(info["fps"] - payload["frames"] / track_duration) < 0.1


def test_inspect_detects_corrupted_sample_prefix(tmp_path):
    out, payload = _record(tmp_path, "c.mp4")
    proc, info = run_json("inspect", out, "--json")
    first = info["first_sample_offset"]
    blob = bytearray(out.read_bytes())
    blob[first:first + 4] = b"\xff\xff\xff\xff"
    bad = tmp_path / "corrupt.mp4"
    bad.write_bytes(bytes(blob))
    proc2, info2 = run_json("inspect", bad, "--json")
    assert proc2.returncode == 2
    assert info2["validation_ok"] is False
    assert "length prefix" in info2["validation"]


def test_inspect_rejects_truncated_mdat(tmp_path):
    out, payload = _record(tmp_path, "t.mp4")
    blob = out.read_bytes()
    cut = blob[: len(blob) - 4096]
    bad = tmp_path / "cut.mp4"
    bad.write_bytes(cut)
    proc = run_json("inspect", bad)[0]
    assert proc.returncode == 2
