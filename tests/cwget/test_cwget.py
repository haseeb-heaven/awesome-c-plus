#!/usr/bin/env python3
"""End-to-end and negative tests for cwget (Modern C+ download manager).

Every test runs the real binary against the local fixture server in
range_server.py (127.0.0.1 only, no external network).

Run:  python3 -m pytest tests/cwget -q
"""

import hashlib
import json
import os
import signal
import subprocess
import sys
import time
import urllib.request

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
APP = os.path.join(ROOT, "apps", "cwget")
BIN = os.path.join(APP, "bin", "cwget")
SERVER = os.path.join(HERE, "range_server.py")


# --------------------------------------------------------------------------
# helpers
# --------------------------------------------------------------------------
def payload(size, seed=0):
    """Must match range_server.payload exactly."""
    block = hashlib.sha256(f"cwget-payload-{seed}".encode()).digest()
    chunks = []
    produced = 0
    counter = 0
    while produced < size:
        piece = hashlib.sha256(block + counter.to_bytes(4, "big")).digest()
        chunks.append(piece)
        produced += len(piece)
        counter += 1
    return b"".join(chunks)[:size]


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def ensure_built():
    if not (os.path.isfile(BIN) and os.access(BIN, os.X_OK)):
        subprocess.run(["bash", os.path.join(APP, "build.sh")], check=True,
                       stdout=subprocess.DEVNULL)
    return BIN


def run(args, cwd, timeout=60, stdin_data=None):
    ensure_built()
    return subprocess.run([BIN] + list(args), cwd=str(cwd), capture_output=True,
                          text=True, timeout=timeout, input=stdin_data)


class Server:
    def __init__(self):
        self.proc = subprocess.Popen(
            [sys.executable, SERVER], stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT, text=True)
        line = self.proc.stdout.readline()
        if not line.startswith("PORT "):
            self.proc.kill()
            raise RuntimeError("range server did not start: " + line)
        self.port = int(line.split()[1])
        self.base = f"http://127.0.0.1:{self.port}"

    def stats(self):
        with urllib.request.urlopen(self.base + "/__stats", timeout=5) as r:
            return json.loads(r.read())

    def reset(self):
        with urllib.request.urlopen(self.base + "/__reset", timeout=5) as r:
            r.read()

    def stop(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()


@pytest.fixture(scope="module")
def srv():
    server = Server()
    yield server
    server.stop()


@pytest.fixture(autouse=True)
def fresh_log(srv):
    srv.reset()
    yield


@pytest.fixture()
def work(tmp_path):
    return tmp_path


def read(path):
    with open(path, "rb") as f:
        return f.read()


# --------------------------------------------------------------------------
# CLI surface
# --------------------------------------------------------------------------
def test_version(work):
    p = run(["--version"], work)
    assert p.returncode == 0
    assert "cwget" in p.stdout and "1.0.0" in p.stdout
    assert "libcurl" in p.stdout


def test_help(work):
    p = run(["--help"], work)
    assert p.returncode == 0
    for needle in ("Usage: cwget", "--segments", "--mirror", "--continue", "--selftest",
                   "--input-file", "--checksum", "Exit codes"):
        assert needle in p.stdout, needle


def test_selftest_unit_tests(work):
    """The built-in unit suite (parsers, planner, state, SHA-256, options)."""
    p = run(["--selftest"], work)
    assert p.returncode == 0, p.stdout[-2000:]
    assert "not ok" not in p.stdout
    last = [l for l in p.stdout.splitlines() if l.startswith("# selftest:")][-1]
    passed = int(last.split()[2])
    assert passed >= 55, last
    assert "0 failed" in last


# --------------------------------------------------------------------------
# download modes
# --------------------------------------------------------------------------
def test_sequential_download(srv, work):
    size = 200_000
    p = run(["-O", "a.bin", f"{srv.base}/file/a.bin?size={size}"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "a.bin") == payload(size)
    assert f"saved 'a.bin' ({size} bytes)" in p.stdout
    log = [e for e in srv.stats()["log"] if e["path"].startswith("/file/a.bin")]
    assert log and log[-1]["status"] == 200


def test_default_output_name_from_url(srv, work):
    p = run([f"{srv.base}/file/report%20final.bin?size=1234"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "report final.bin") == payload(1234)


def test_directory_prefix(srv, work):
    p = run(["-P", "downloads/nested", f"{srv.base}/file/p.bin?size=4321"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "downloads" / "nested" / "p.bin") == payload(4321)


def test_segmented_download(srv, work):
    size = 1_000_000
    p = run(["--segments", "4", "-O", "seg.bin", f"{srv.base}/file/seg.bin?size={size}"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "seg.bin") == payload(size)
    log = [e for e in srv.stats()["log"] if e["path"].startswith("/file/seg.bin")]
    ranged = [e for e in log if e["status"] == 206]
    # 1 probe (bytes=0-0) + 4 segment requests
    assert len(ranged) >= 5, log
    served = [e["served"] for e in log if e.get("served") and e["served"] != [0, 0]]
    assert len(served) == 4
    covered = sorted(tuple(s) for s in served)
    assert covered[0][0] == 0 and covered[-1][1] == size - 1
    for a, b in zip(covered, covered[1:]):
        assert a[1] + 1 == b[0], covered
    assert not (work / "seg.bin.cwget").exists()


def test_segmented_runs_in_parallel(srv, work):
    size = 400_000
    p = run(["--segments", "4", "--min-segment-size", "1000", "-O", "par.bin",
             f"{srv.base}/slow/par.bin?size={size}&rate=200000"], work, timeout=60)
    assert p.returncode == 0, p.stderr
    assert read(work / "par.bin") == payload(size)
    st = srv.stats()
    assert st["max_concurrent"] >= 2, f"expected parallel segment connections, saw {st['max_concurrent']}"


def test_segmented_falls_back_when_range_unsupported(srv, work):
    size = 200_000
    p = run(["--segments", "4", "--min-segment-size", "1000", "-O", "nr.bin",
             f"{srv.base}/norange/nr.bin?size={size}"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "nr.bin") == payload(size)
    log = [e for e in srv.stats()["log"] if e["path"].startswith("/norange/nr.bin")]
    statuses = {e["status"] for e in log}
    assert 200 in statuses
    assert 206 not in statuses


def test_segmented_ignores_tiny_files(srv, work):
    """Below 2 x min-segment-size the planner keeps one stream."""
    p = run(["--segments", "4", "-O", "tiny.bin", f"{srv.base}/file/tiny.bin?size=5000"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "tiny.bin") == payload(5000)
    log = [e for e in srv.stats()["log"] if e["path"].startswith("/file/tiny.bin")]
    served = [e for e in log if e["status"] == 206 and e["served"] != [0, 0]]
    assert served == []


def test_chunked_response_without_length(srv, work):
    size = 100_000
    p = run(["-O", "ch.bin", f"{srv.base}/chunked/ch.bin?size={size}"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "ch.bin") == payload(size)


def test_redirect_followed(srv, work):
    target = "/file/rd.bin%3Fsize%3D2048"
    p = run(["-O", "rd.bin", f"{srv.base}/redirect?to={target}"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "rd.bin") == payload(2048)


# --------------------------------------------------------------------------
# resume
# --------------------------------------------------------------------------
def test_resume_sequential_uses_range(srv, work):
    size = 200_000
    (work / "res.bin").write_bytes(payload(size)[:40_000])
    p = run(["-c", "-O", "res.bin", f"{srv.base}/file/res.bin?size={size}"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "res.bin") == payload(size)
    log = [e for e in srv.stats()["log"] if e["path"].startswith("/file/res.bin")]
    assert any(e["range"] == "bytes=40000-" for e in log), log
    assert any(e["status"] == 206 for e in log)


def test_resume_on_server_without_range_restarts_cleanly(srv, work):
    """A server that ignores Range answers 200: the partial file must be reset."""
    size = 120_000
    (work / "nrres.bin").write_bytes(payload(size)[:30_000])
    p = run(["-c", "-O", "nrres.bin", f"{srv.base}/norange/nrres.bin?size={size}"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "nrres.bin") == payload(size)


def test_continue_when_already_complete(srv, work):
    size = 5000
    (work / "done.bin").write_bytes(payload(size))
    p = run(["-c", "-O", "done.bin", f"{srv.base}/file/done.bin?size={size}"], work)
    assert p.returncode == 0, p.stderr
    assert "already complete" in p.stdout
    assert read(work / "done.bin") == payload(size)


def test_segmented_kill_then_resume_from_state(srv, work):
    size = 400_000
    url = f"{srv.base}/slow/big.bin?size={size}&rate=80000"
    ensure_built()
    proc = subprocess.Popen([BIN, "--segments", "4", "--min-segment-size", "1000",
                             "--progress=plain", "-O", "big.bin", url],
                            cwd=str(work), stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                            text=True)
    state = work / "big.bin.cwget"
    deadline = time.time() + 10
    progress_seen = False
    while time.time() < deadline:
        time.sleep(0.25)
        if state.exists() and state.stat().st_size > 0:
            text = state.read_text()
            lines = [l for l in text.strip().splitlines() if l and l[0].isdigit()]
            if lines and any(int(l.split()[2]) > 0 for l in lines):
                progress_seen = True
                break
    proc.send_signal(signal.SIGKILL)
    proc.wait(timeout=5)
    assert progress_seen, "progress thread never persisted segment progress"
    saved = {}
    for l in state.read_text().strip().splitlines():
        if l and l[0].isdigit():
            a, b, c = (int(x) for x in l.split())
            saved[a] = c
    assert any(v > 0 for v in saved.values()), state.read_text()
    assert len(saved) == 4

    # Resume with the identical URL (the state file is keyed by URL + size).
    p = run(["-c", "--segments", "4", "--min-segment-size", "1000", "-O", "big.bin", url],
            work, timeout=90)
    assert p.returncode == 0, p.stderr
    assert read(work / "big.bin") == payload(size)
    assert not state.exists(), "state file must be removed after a completed download"
    # the resumed run must have requested ranges starting past zero
    log = [e for e in srv.stats()["log"] if e["path"].startswith("/slow/big.bin")]
    resumed_ranges = [e["range"] for e in log if e["range"] and not e["range"].endswith("-0")]
    assert any(not r.startswith("bytes=0-") and not r.startswith("bytes=100000-")
               and not r.startswith("bytes=200000-") and not r.startswith("bytes=300000-")
               for r in resumed_ranges), resumed_ranges


def test_corrupt_state_file_is_ignored(srv, work):
    size = 64_000
    (work / "c.bin").write_bytes(b"\x00" * 1000)
    (work / "c.bin.cwget").write_text("not a state file\n0 1 2\n")
    p = run(["-c", "--segments", "4", "--min-segment-size", "1000", "-O", "c.bin",
             f"{srv.base}/file/c.bin?size={size}"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "c.bin") == payload(size)
    assert not (work / "c.bin.cwget").exists()


def test_stalled_stream_resumes_within_run(srv, work):
    size = 100_000
    p = run(["--tries", "3", "--retry-delay", "0.05", "-O", "st.bin",
             f"{srv.base}/stall/st1?size={size}&cut=40000&fail=1"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "st.bin") == payload(size)
    log = [e for e in srv.stats()["log"] if e["path"].startswith("/stall/st1")]
    assert any(e["range"] == "bytes=40000-" for e in log), log


def test_failed_segmented_run_keeps_resumable_state(srv, work):
    """A segmented run that exhausts its retries leaves state that -c finishes."""
    url = f"{srv.base}/stall/seg2?size=400000&cut=30000&fail=10"
    p = run(["--segments", "4", "--min-segment-size", "1000", "--tries", "1",
             "-O", "fs.bin", url], work)
    assert p.returncode == 4
    data = read(work / "fs.bin")
    want = payload(400000)
    assert len(data) == 400000
    assert data[:30000] == want[:30000]
    assert data[30000:100000] == b"\x00" * 70000
    assert data[100000:130000] == want[100000:130000]
    state = (work / "fs.bin.cwget").read_text()
    lines = [l for l in state.splitlines() if l and l[0].isdigit()]
    assert len(lines) == 4
    assert all(int(l.split()[2]) == 30000 for l in lines), state
    p = run(["-c", "--segments", "4", "--min-segment-size", "1000", "--tries", "3",
             "--retry-delay", "0.05", "-O", "fs.bin", url], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "fs.bin") == payload(400000)
    assert not (work / "fs.bin.cwget").exists()


def test_segmented_segment_retry_after_cut(srv, work):
    size = 400_000
    p = run(["--segments", "4", "--min-segment-size", "1000", "--tries", "3",
             "--retry-delay", "0.05", "-O", "ss.bin",
             f"{srv.base}/stall/seg1?size={size}&cut=30000&fail=8"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "ss.bin") == payload(size)


# --------------------------------------------------------------------------
# retry, mirrors, errors
# --------------------------------------------------------------------------
def test_retry_until_success(srv, work):
    p = run(["--tries", "4", "--retry-delay", "0.05", "-O", "fl.bin",
             f"{srv.base}/flaky/k1?size=10000&fails=2"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "fl.bin") == payload(10000, 3)
    log = [e for e in srv.stats()["log"] if e["path"].startswith("/flaky/k1")]
    assert [e["status"] for e in log] == [503, 503, 200]


def test_retry_exhausted_returns_8(srv, work):
    p = run(["--tries", "2", "--retry-delay", "0.01", "-O", "x.bin", f"{srv.base}/status/503"], work)
    assert p.returncode == 8
    assert "HTTP 503" in p.stderr
    assert not (work / "x.bin").exists() or (work / "x.bin").stat().st_size == 0


def test_no_retry_on_404(srv, work):
    p = run(["--tries", "5", "--retry-delay", "1", "-O", "x.bin", f"{srv.base}/status/404"], work)
    assert p.returncode == 8
    assert "HTTP 404 Not Found" in p.stderr
    log = [e for e in srv.stats()["log"] if e["path"] == "/status/404"]
    assert len(log) == 1, log


def test_segmented_404_fails(srv, work):
    p = run(["--segments", "4", "--tries", "1", "-O", "x.bin", f"{srv.base}/status/404"], work)
    assert p.returncode == 8
    assert "404" in p.stderr


def test_error_body_never_reaches_output_file(srv, work):
    p = run(["--tries", "1", "-O", "err.bin", f"{srv.base}/status/503"], work)
    assert p.returncode == 8
    assert not (work / "err.bin").exists() or read(work / "err.bin") == b""


def test_mirror_failover_sequential(srv, work):
    size = 50_000
    p = run(["--tries", "1", "--mirror", f"{srv.base}/file/mirror.bin?size={size}",
             "-O", "mir.bin", f"{srv.base}/status/503"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "mir.bin") == payload(size)


def test_mirror_failover_segmented(srv, work):
    size = 300_000
    p = run(["--segments", "4", "--min-segment-size", "1000", "--tries", "1",
             "--mirror", f"{srv.base}/file/mirror2.bin?size={size}",
             "-O", "mir2.bin", f"{srv.base}/status/500"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "mir2.bin") == payload(size)


def test_mirror_all_fail(srv, work):
    p = run(["--tries", "1", "--retry-delay", "0.01",
             "--mirror", f"{srv.base}/status/404", "-O", "none.bin", f"{srv.base}/status/503"], work)
    assert p.returncode in (4, 8)
    assert p.stderr.strip() != ""


def test_unreachable_host_returns_4(work):
    p = run(["--tries", "1", "--connect-timeout", "2", "-O", "u.bin",
             "http://127.0.0.1:1/file.bin"], work, timeout=30)
    assert p.returncode == 4
    assert "cwget:" in p.stderr


def test_stall_timeout(srv, work):
    p = run(["--tries", "1", "--timeout", "1", "-O", "h.bin", f"{srv.base}/hang?ms=2500&size=64"],
            work, timeout=30)
    assert p.returncode == 4
    low = p.stderr.lower()
    assert "timeout" in low or "timed out" in low or "too slow" in low


def test_basic_auth(srv, work):
    url = f"{srv.base}/auth/au.bin?size=4096"
    p = run(["--tries", "1", "-O", "no.bin", url], work)
    assert p.returncode == 8 and "401" in p.stderr
    p = run(["--tries", "1", "--user", "alice:secret", "-O", "au.bin", url], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "au.bin") == payload(4096, 7)
    p = run(["--tries", "1", "--user", "alice:wrong", "-O", "bad.bin", url], work)
    assert p.returncode == 8


def test_custom_headers_and_user_agent(srv, work):
    p = run(["--header", "X-Custom: hello-42", "--user-agent", "cwget-test/9",
             "-O", "echo.json", f"{srv.base}/echo"], work)
    assert p.returncode == 0, p.stderr
    doc = json.loads((work / "echo.json").read_text())
    assert doc["x_custom"] == "hello-42"
    assert doc["user_agent"] == "cwget-test/9"


# --------------------------------------------------------------------------
# checksum, queue, options, output modes
# --------------------------------------------------------------------------
def test_checksum_ok(srv, work):
    data = payload(10_000)
    p = run(["--checksum", "sha256:" + sha256(data), "-O", "ck.bin",
             f"{srv.base}/file/ck.bin?size=10000"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "ck.bin") == data


def test_checksum_mismatch(srv, work):
    p = run(["--checksum", "sha256:" + "0" * 64, "-O", "ck2.bin",
             f"{srv.base}/file/ck2.bin?size=10000"], work)
    assert p.returncode == 1
    assert "checksum mismatch" in p.stderr


def test_checksum_option_rejects_garbage(work):
    p = run(["--checksum", "md5:abcd", "-O", "c.bin", "http://127.0.0.1:1/x"], work)
    assert p.returncode == 2
    assert "checksum" in p.stderr


def test_queue_file(srv, work):
    size_a, size_b, size_c = 3000, 4000, 5000
    q = work / "queue.txt"
    q.write_text(
        "# comment line\n\n"
        f"{srv.base}/file/qa.bin?size={size_a}\n"
        f"{srv.base}/file/qb.bin?size={size_b} out=renamed.bin segments=2\n"
        f"{srv.base}/status/503 mirror={srv.base}/file/qc.bin?size={size_c} out=qc.bin\n"
    )
    p = run(["--tries", "1", "-i", "queue.txt"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "qa.bin") == payload(size_a)
    assert read(work / "renamed.bin") == payload(size_b)
    assert read(work / "qc.bin") == payload(size_c)
    assert "finished: 3 saved, 0 failed" in p.stdout


def test_queue_from_stdin(srv, work):
    stdin = f"{srv.base}/file/stdin.bin?size=2222\n"
    p = run(["-i", "-"], work, stdin_data=stdin)
    assert p.returncode == 0, p.stderr
    assert read(work / "stdin.bin") == payload(2222)


def test_queue_missing_file(work):
    p = run(["-i", "does-not-exist.txt"], work)
    assert p.returncode == 2
    assert "cannot open queue file" in p.stderr


def test_queue_bad_line_reports_line_number(srv, work):
    q = work / "bad.txt"
    q.write_text("# ok\nftp://host/file\n")
    p = run(["-i", "bad.txt"], work)
    assert p.returncode == 2
    assert "line 2" in p.stderr


def test_negative_usage(work):
    cases = [
        (["--bogus", "http://127.0.0.1:1/x"], "unknown option"),
        (["ftp://host/file"], "not an http"),
        (["--segments", "99", "http://127.0.0.1:1/x"], "segments"),
        (["--segments", "0", "http://127.0.0.1:1/x"], "segments"),
        (["--tries", "abc", "http://127.0.0.1:1/x"], "tries"),
        (["--timeout", "-1", "http://127.0.0.1:1/x"], "timeout"),
        (["--progress", "fancy", "http://127.0.0.1:1/x"], "progress"),
        (["--mirror", "ftp://m/x", "http://127.0.0.1:1/x"], "mirror"),
        (["-O"], "requires a value"),
        (["--output-document"], "requires a value"),
        (["-O", "one.bin", "http://127.0.0.1:1/a", "http://127.0.0.1:1/b"], "multiple URLs"),
    ]
    for args, needle in cases:
        p = run(args, work)
        assert p.returncode == 2, (args, p.returncode, p.stderr)
        assert needle in p.stderr, (args, p.stderr)
        assert "cwget:" in p.stderr


def test_no_url_is_usage_error(work):
    p = run([], work)
    assert p.returncode == 2
    assert "no URL specified" in p.stderr


def test_no_clobber_skips_existing(srv, work):
    (work / "keep.bin").write_bytes(b"original")
    p = run(["--no-clobber", "-O", "keep.bin", f"{srv.base}/file/keep.bin?size=9999"], work)
    assert p.returncode == 0
    assert "skipped" in p.stdout
    assert read(work / "keep.bin") == b"original"


def test_progress_plain_records(srv, work):
    p = run(["--progress=plain", "-O", "pr.bin", f"{srv.base}/slow/pr.bin?size=60000&rate=40000"],
            work)
    assert p.returncode == 0, p.stderr
    lines = [l for l in p.stderr.splitlines() if l.startswith("PROGRESS ")]
    assert lines, p.stderr
    assert "label=pr.bin" in lines[0]
    assert "done=" in lines[0] and "total=" in lines[0] and "speed=" in lines[0]


def test_quiet_silences_output(srv, work):
    p = run(["-q", "-O", "q.bin", f"{srv.base}/file/q.bin?size=2000"], work)
    assert p.returncode == 0
    assert p.stdout == ""
    assert p.stderr == ""
    assert read(work / "q.bin") == payload(2000)


def test_json_result(srv, work):
    p = run(["--json", "-O", "j.bin", f"{srv.base}/file/j.bin?size=5000"], work)
    assert p.returncode == 0, p.stderr
    doc = json.loads(p.stdout.strip())
    assert doc["status"] == "ok"
    assert doc["bytes"] == 5000
    assert doc["file"] == "j.bin"
    assert doc["url"].endswith("size=5000")


def test_json_error_result(srv, work):
    p = run(["--json", "--tries", "1", "-O", "je.bin", f"{srv.base}/status/404"], work)
    assert p.returncode == 8
    doc = json.loads(p.stdout.strip())
    assert doc["status"] == "error"
    assert "404" in doc["error"]


def test_limit_rate_throttles(srv, work):
    size = 200_000
    t0 = time.time()
    p = run(["--limit-rate", "100000", "-O", "lr.bin", f"{srv.base}/file/lr.bin?size={size}"],
            work, timeout=30)
    elapsed = time.time() - t0
    assert p.returncode == 0, p.stderr
    assert read(work / "lr.bin") == payload(size)
    assert elapsed >= 1.5, f"limit-rate did not slow the transfer ({elapsed:.2f}s)"


def test_multiple_urls_summary(srv, work):
    p = run([f"{srv.base}/file/m1.bin?size=1111", f"{srv.base}/file/m2.bin?size=2222"], work)
    assert p.returncode == 0, p.stderr
    assert read(work / "m1.bin") == payload(1111)
    assert read(work / "m2.bin") == payload(2222)
    assert "finished: 2 saved, 0 failed" in p.stdout


def test_partial_failure_exit_code_combines(srv, work):
    p = run(["--tries", "1", f"{srv.base}/file/ok1.bin?size=100", f"{srv.base}/status/404"], work)
    assert p.returncode == 8
    assert (work / "ok1.bin").exists()
    assert "finished: 1 saved, 1 failed" in p.stdout
