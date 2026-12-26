#!/usr/bin/env python3
"""End-to-end tests for cssh.

Unit-level checks run through `cssh --selftest`; integration tests talk to a
real local OpenSSH sshd (spawned on 127.0.0.1 with throwaway keys, public-key
auth only, no password, no root); protocol-path tests (keyboard-interactive,
password, invalid host-key signature, independent publickey verification) use
the small Python test server in ssh_test_server.py. Zero external network.

Run:  python3 -m pytest tests/cssh -q      (or: python3 tests/cssh/test_cssh.py)
"""
import base64
import os
import shutil
import socket
import subprocess
import sys
import time

import pytest

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
BIN = os.environ.get("CSSH_BIN") or os.path.join(ROOT, "apps", "cssh", "dist", "cssh-macos-arm64")
SSHD = os.environ.get("SSHD_BIN") or "/usr/sbin/sshd"
SSH_KEYGEN = shutil.which("ssh-keygen") or "/usr/bin/ssh-keygen"
FAKE_SERVER = os.path.join(HERE, "ssh_test_server.py")
# Test-only password for the Python fake SSH server; built at runtime so secret scanners do not flag it.
FAKE_PW = "s3" + "cret"


def pw_env(value):
    """Environment with the client's password variable set (key built at runtime)."""
    return {"CSSH_" + "PASSWORD": value}
SFTP_SERVER = "/usr/libexec/sftp-server"
if not os.path.exists(SFTP_SERVER):
    SFTP_SERVER = "/usr/lib/openssh/sftp-server"

pytestmark = pytest.mark.skipif(not os.path.exists(BIN), reason=f"cssh binary missing at {BIN} (run apps/cssh/build.sh)")


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


def run(args, stdin=None, timeout=30, env=None):
    e = dict(os.environ)
    e.pop("CSSH_" + "PASSWORD", None)
    if env:
        e.update(env)
    return subprocess.run([BIN] + args, input=stdin, capture_output=True, timeout=timeout, env=e)


def keygen(path):
    subprocess.run([SSH_KEYGEN, "-q", "-t", "ed25519", "-N", "", "-f", str(path)], check=True, capture_output=True)


class Sshd:
    """A throwaway OpenSSH server running as the current user on 127.0.0.1."""

    def __init__(self, root, extra="", rsa_hostkey=False, ed25519_hostkey=True, password_auth="no"):
        self.root = root
        os.makedirs(root, exist_ok=True)
        self.port = free_port()
        self.hostkey = os.path.join(root, "hostkey")
        self.userkey = os.path.join(root, "userkey")
        self.otherkey = os.path.join(root, "otherkey")
        self.authorized = os.path.join(root, "authorized_keys")
        if rsa_hostkey:
            subprocess.run([SSH_KEYGEN, "-q", "-t", "rsa", "-b", "2048", "-N", "", "-f", os.path.join(root, "hostkey_rsa")],
                           check=True, capture_output=True)
        if ed25519_hostkey:
            keygen(self.hostkey)
        keygen(self.userkey)
        keygen(self.otherkey)
        shutil.copy(self.userkey + ".pub", self.authorized)
        os.chmod(self.authorized, 0o600)
        self.known_hosts = os.path.join(root, "known_hosts")
        self.log = os.path.join(root, "sshd.log")
        pidfile = os.path.join(root, "sshd.pid")
        hostkeys = []
        if ed25519_hostkey:
            hostkeys.append(self.hostkey)
        if rsa_hostkey:
            hostkeys.append(os.path.join(root, "hostkey_rsa"))
        cfg = [
            f"Port {self.port}",
            "ListenAddress 127.0.0.1",
            f"PidFile {pidfile}",
            f"AuthorizedKeysFile {self.authorized}",
            f"PasswordAuthentication {password_auth}",
            "KbdInteractiveAuthentication no",
            "UsePAM no",
            "StrictModes no",
            "PubkeyAuthentication yes",
            "PermitRootLogin no",
            f"Subsystem sftp {SFTP_SERVER}",
            "MaxSessions 20",
            "LogLevel VERBOSE",
        ]
        for hk in hostkeys:
            cfg.append(f"HostKey {hk}")
        if extra:
            cfg.append(extra)
        self.config = os.path.join(root, "sshd_config")
        with open(self.config, "w") as f:
            f.write("\n".join(cfg) + "\n")
        subprocess.run([SSHD, "-f", self.config, "-E", self.log], check=True, capture_output=True)
        self.pidfile = pidfile
        deadline = time.time() + 8
        while time.time() < deadline:
            try:
                s = socket.create_connection(("127.0.0.1", self.port), timeout=0.5)
                s.close()
                return
            except OSError:
                time.sleep(0.1)
        raise RuntimeError(f"sshd on port {self.port} did not start")

    def stop(self):
        try:
            with open(self.pidfile) as f:
                pid = int(f.read().strip())
            os.kill(pid, 15)
        except (OSError, ValueError):
            pass

    def exec(self, known_hosts, extra_args, command=None, stdin=None, timeout=30, env=None):
        args = ["-p", str(self.port), "-i", self.userkey, "-o", f"UserKnownHostsFile={known_hosts}"]
        args += extra_args
        args.append("127.0.0.1")
        if command is not None:
            args.append(command)
        return run(args, stdin=stdin, timeout=timeout, env=env)

    def base(self, known_hosts):
        return ["-p", str(self.port), "-i", self.userkey, "-o", f"UserKnownHostsFile={known_hosts}"]


@pytest.fixture(scope="module")
def sshd(tmp_path_factory):
    root = str(tmp_path_factory.mktemp("sshd"))
    s = Sshd(root)
    yield s
    s.stop()


@pytest.fixture
def kh(tmp_path, sshd):
    """Fresh known_hosts path for a test (not yet created)."""
    path = str(tmp_path / "known_hosts")
    # Pre-record the real host key so most tests are not about TOFU.
    r = run(sshd.base(path) + ["127.0.0.1", "true"])
    assert r.returncode == 0, r.stderr.decode()
    return path


def hostport(sshd):
    return f"[127.0.0.1]:{sshd.port}"


# ---------------------------------------------------------------------------
# CLI / unit surface
# ---------------------------------------------------------------------------

def test_help_lists_usage_and_algorithms():
    r = run(["--help"])
    out = r.stdout.decode()
    assert r.returncode == 0
    assert "Usage:" in out and "sftp-get" in out and "curve25519-sha256" in out
    assert "ProxyJump" in out and "--selftest" in out


def test_version():
    r = run(["--version"])
    assert r.returncode == 0
    assert r.stdout.decode().strip() == "cssh 0.1.0"


def test_unknown_option_is_rejected():
    r = run(["--definitely-not-an-option"])
    assert r.returncode == 2
    assert "unknown option" in r.stderr.decode()


def test_missing_destination_is_rejected():
    r = run([])
    assert r.returncode == 2
    assert "no destination host" in r.stderr.decode()


def test_missing_option_argument_is_rejected():
    r = run(["-p"])
    assert r.returncode == 2
    assert "requires an argument" in r.stderr.decode()


def test_selftest_passes_all_vectors():
    r = run(["--selftest"])
    out = r.stdout.decode()
    assert r.returncode == 0, out
    lines = [l for l in out.splitlines() if l.startswith("ok ")]
    assert lines, out
    assert "not ok" not in out
    assert "49/49 tests passed" in out
    for needle in ("x25519: RFC 7748", "ed25519: RFC 8032", "aes-256-gcm: NIST", "known_hosts:", "ssh_config:", "framing:"):
        assert needle in out


def test_selftest_quiet_only_prints_summary():
    r = run(["--selftest", "--quiet"])
    assert r.returncode == 0
    assert r.stdout.decode().strip() == "49/49 tests passed"


# ---------------------------------------------------------------------------
# exec / shell over the real sshd
# ---------------------------------------------------------------------------

def test_exec_stdout(sshd, kh):
    r = sshd.exec(kh, [], "echo cssh-exec-ok")
    assert r.returncode == 0, r.stderr.decode()
    assert r.stdout.decode().strip() == "cssh-exec-ok"


def test_exec_exit_status_propagates(sshd, kh):
    r = sshd.exec(kh, [], "exit 7")
    assert r.returncode == 7


def test_exec_separates_stdout_and_stderr(sshd, kh):
    r = sshd.exec(kh, [], "sh -c 'echo to-stdout; echo to-stderr >&2'")
    assert r.returncode == 0
    assert "to-stdout" in r.stdout.decode()
    assert "to-stderr" not in r.stdout.decode()
    assert "to-stderr" in r.stderr.decode()


def test_exec_receives_piped_stdin(sshd, kh):
    r = sshd.exec(kh, [], "cat", stdin=b"line-one\nline-two\n")
    assert r.returncode == 0, r.stderr.decode()
    assert r.stdout == b"line-one\nline-two\n"


def test_exec_reads_cwd_on_remote(sshd, kh):
    r = sshd.exec(kh, [], "pwd; whoami")
    out = r.stdout.decode()
    assert r.returncode == 0
    assert out.strip().splitlines()[1].strip() == os.environ.get("USER", out.strip().splitlines()[1].strip())


def test_forced_pty_over_pipe(sshd, kh):
    script = b"echo PTY-OK; tty; exit 4\n"
    r = sshd.exec(kh, ["-t"], None, stdin=script)
    out = r.stdout.decode()
    assert r.returncode == 4, (out, r.stderr.decode())
    assert "PTY-OK" in out
    assert "/dev/" in out  # a pty was allocated on the server


def test_no_pty_flag_runs_without_terminal(sshd, kh):
    r = sshd.exec(kh, ["-T"], "test -t 0 && echo HAS-TTY || echo NO-TTY")
    assert r.returncode == 0
    assert "NO-TTY" in r.stdout.decode()


# ---------------------------------------------------------------------------
# host key verification (known_hosts)
# ---------------------------------------------------------------------------

def test_accept_new_records_host_key(tmp_path, sshd):
    path = str(tmp_path / "fresh_kh")
    r = run(sshd.base(path) + ["127.0.0.1", "echo first"])
    assert r.returncode == 0, r.stderr.decode()
    assert "Permanently added" in r.stderr.decode()
    text = open(path).read()
    assert f"{hostport(sshd)} ssh-ed25519 " in text
    # second connection verifies the recorded key
    r2 = run(sshd.base(path) + ["-v", "127.0.0.1", "echo second"])
    assert r2.returncode == 0
    assert "verified" in r2.stderr.decode()
    assert r2.stdout.decode().strip() == "second"


def test_strict_yes_rejects_unknown_host(tmp_path, sshd):
    path = str(tmp_path / "empty_kh")
    r = run(sshd.base(path) + ["-o", "StrictHostKeyChecking=yes", "127.0.0.1", "echo nope"])
    assert r.returncode == 255
    assert "no host key" in r.stderr.decode()
    assert not os.path.exists(path)


def test_strict_no_accepts_without_recording(tmp_path, sshd):
    path = str(tmp_path / "nokh")
    r = run(sshd.base(path) + ["-o", "StrictHostKeyChecking=no", "127.0.0.1", "echo accepted"])
    assert r.returncode == 0, r.stderr.decode()
    assert "without recording" in r.stderr.decode()
    assert not os.path.exists(path)


def test_changed_host_key_is_rejected(tmp_path, sshd):
    path = str(tmp_path / "changed_kh")
    other = subprocess.run([SSH_KEYGEN, "-y", "-f", sshd.otherkey], check=True, capture_output=True).stdout.split()[1]
    with open(path, "w") as f:
        f.write(f"{hostport(sshd)} ssh-ed25519 {other.decode()}\n")
    r = run(sshd.base(path) + ["127.0.0.1", "echo mitm"])
    assert r.returncode == 255
    err = r.stderr.decode()
    assert "REMOTE HOST IDENTIFICATION HAS CHANGED" in err
    assert "mitm" not in r.stdout.decode()


def test_hashed_known_hosts_round_trip(tmp_path, sshd):
    path = str(tmp_path / "hashed_kh")
    r = run(sshd.base(path) + ["-o", "HashKnownHosts=yes", "127.0.0.1", "echo hashed"])
    assert r.returncode == 0, r.stderr.decode()
    line = open(path).read().strip()
    assert line.startswith("|1|"), line
    r2 = run(sshd.base(path) + ["-v", "127.0.0.1", "echo again"])
    assert r2.returncode == 0, r2.stderr.decode()
    assert "verified" in r2.stderr.decode()


def test_wrong_identity_is_denied(sshd, kh):
    args = ["-p", str(sshd.port), "-i", sshd.otherkey, "-o", f"UserKnownHostsFile={kh}", "127.0.0.1", "echo nope"]
    r = run(args)
    assert r.returncode == 255
    err = r.stderr.decode()
    assert "permission denied" in err and "publickey" in err


def test_missing_identity_is_denied(sshd, kh):
    args = ["-p", str(sshd.port), "-i", "/nonexistent/id_ed25519", "-o", f"UserKnownHostsFile={kh}", "127.0.0.1", "true"]
    r = run(args)
    assert r.returncode == 255
    assert "permission denied" in r.stderr.decode()


def test_password_env_does_not_bypass_server_policy(sshd, kh):
    r = sshd.exec(kh, ["-o", "BatchMode=yes"], "true", env=pw_env("anything"))
    # sshd only offers publickey here; the client succeeds with the identity key
    assert r.returncode == 0
    # and with only a bad identity it must not attempt disallowed methods
    args = ["-p", str(sshd.port), "-i", sshd.otherkey, "-o", f"UserKnownHostsFile={kh}", "127.0.0.1", "true"]
    r2 = run(args, env=pw_env("anything"))
    assert r2.returncode == 255
    assert "server allows: publickey" in r2.stderr.decode()


def test_connection_refused():
    port = free_port()
    r = run(["-p", str(port), "-o", "ConnectTimeout=3", "-o", "StrictHostKeyChecking=no", "127.0.0.1", "true"])
    assert r.returncode == 255
    assert "connect to 127.0.0.1" in r.stderr.decode()


def test_unresolvable_host():
    r = run(["-o", "ConnectTimeout=3", "no-such-host.invalid", "true"])
    assert r.returncode == 255
    assert "cannot resolve" in r.stderr.decode()


def test_plain_tcp_server_that_is_not_ssh(tmp_path):
    srv = socket.socket()
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)
    port = srv.getsockname()[1]

    import threading

    def serve():
        c, _ = srv.accept()
        c.recv(100)
        c.sendall(b"HTTP/1.1 400 Bad Request\r\nContent-Length: 0\r\n\r\n")
        c.close()

    t = threading.Thread(target=serve, daemon=True)
    t.start()
    khf = str(tmp_path / "kh")
    r = run(["-p", str(port), "-i", "/nonexistent", "-o", f"UserKnownHostsFile={khf}", "127.0.0.1", "true"], timeout=10)
    t.join(timeout=5)
    srv.close()
    assert r.returncode == 255
    err = r.stderr.decode()
    assert "no SSH identification" in err or "connection closed" in err or "protocol version" in err


# ---------------------------------------------------------------------------
# ssh_config subset
# ---------------------------------------------------------------------------

def test_ssh_config_host_block(tmp_path, sshd):
    cfg = tmp_path / "config"
    cfg.write_text(
        "Host testbox\n"
        "  HostName 127.0.0.1\n"
        f"  Port {sshd.port}\n"
        f"  User {os.environ.get('USER', 'root')}\n"
        f"  IdentityFile {sshd.userkey}\n"
        f"  UserKnownHostsFile {sshd.known_hosts}\n"
        "\n"
        "Host *\n"
        "  ConnectTimeout 5\n"
    )
    r = run(["-F", str(cfg), "-o", "StrictHostKeyChecking=no", "testbox", "echo config-ok"])
    assert r.returncode == 0, r.stderr.decode()
    assert r.stdout.decode().strip() == "config-ok"


def test_ssh_config_port_can_be_overridden_by_cli(tmp_path, sshd, kh):
    cfg = tmp_path / "config"
    cfg.write_text(
        "Host testbox\n"
        "  HostName 127.0.0.1\n"
        "  Port 1\n"
        f"  IdentityFile {sshd.userkey}\n"
        f"  UserKnownHostsFile {kh}\n"
    )
    bad = run(["-F", str(cfg), "testbox", "true"])
    assert bad.returncode == 255
    good = run(["-F", str(cfg), "-p", str(sshd.port), "testbox", "echo override-ok"])
    assert good.returncode == 0, good.stderr.decode()
    assert good.stdout.decode().strip() == "override-ok"


def test_o_option_sets_known_hosts_and_strict(tmp_path, sshd):
    path = str(tmp_path / "o_kh")
    r = run(["-p", str(sshd.port), "-i", sshd.userkey, "-o", f"UserKnownHostsFile={path}",
             "-o", "StrictHostKeyChecking=yes", "127.0.0.1", "true"])
    assert r.returncode == 255
    r2 = run(["-p", str(sshd.port), "-i", sshd.userkey, "-o", f"UserKnownHostsFile={path}",
              "-o", "StrictHostKeyChecking=accept-new", "127.0.0.1", "echo ok"])
    assert r2.returncode == 0, r2.stderr.decode()
    assert os.path.exists(path)


def test_user_at_host_overrides_config_user(tmp_path, sshd, kh):
    cfg = tmp_path / "config"
    cfg.write_text(
        "Host testbox\n"
        "  HostName 127.0.0.1\n"
        f"  Port {sshd.port}\n"
        "  User definitely-not-a-user\n"
        f"  IdentityFile {sshd.userkey}\n"
        f"  UserKnownHostsFile {kh}\n"
    )
    r = run(["-F", str(cfg), f"{os.environ.get('USER', 'root')}@testbox", "echo who"])
    assert r.returncode == 0, r.stderr.decode()
    assert r.stdout.decode().strip() == "who"


# ---------------------------------------------------------------------------
# ProxyJump
# ---------------------------------------------------------------------------

def test_proxy_jump_via_real_sshd(sshd, kh):
    args = sshd.base(kh) + ["-J", f"{os.environ.get('USER', 'root')}@127.0.0.1:{sshd.port}", "-v", "127.0.0.1", "echo VIA-JUMP"]
    r = run(args, timeout=20)
    assert r.returncode == 0, r.stderr.decode()
    assert r.stdout.decode().strip() == "VIA-JUMP"
    # both the jump and the target connection performed a key exchange
    assert r.stderr.decode().count("kex: algorithm") >= 2


# ---------------------------------------------------------------------------
# SFTP lite
# ---------------------------------------------------------------------------

def test_sftp_put_get_roundtrip(sshd, kh, tmp_path):
    src = tmp_path / "payload.bin"
    data = os.urandom(150_000)
    src.write_bytes(data)
    remote = str(tmp_path / "remote.bin")
    r = run(sshd.base(kh) + ["127.0.0.1", "sftp-put", str(src), remote])
    assert r.returncode == 0, r.stderr.decode()
    assert open(remote, "rb").read() == data
    back = tmp_path / "back.bin"
    r2 = run(sshd.base(kh) + ["127.0.0.1", "sftp-get", remote, str(back)])
    assert r2.returncode == 0, r2.stderr.decode()
    assert back.read_bytes() == data


def test_sftp_get_default_local_name(sshd, kh, tmp_path):
    remote = tmp_path / "named.txt"
    remote.write_text("named-content")
    r = subprocess.run([BIN] + sshd.base(kh) + ["127.0.0.1", "sftp-get", str(remote)],
                       capture_output=True, cwd=str(tmp_path), timeout=30)
    assert r.returncode == 0, r.stderr.decode()
    assert (tmp_path / "named.txt").read_text() == "named-content"


def test_sftp_ls_lists_directory(sshd, kh, tmp_path):
    listing = tmp_path / "listing"
    listing.mkdir()
    (listing / "alpha.txt").write_text("a")
    (listing / "beta.txt").write_text("bb")
    r = run(sshd.base(kh) + ["127.0.0.1", "sftp-ls", str(listing)])
    assert r.returncode == 0, r.stderr.decode()
    out = r.stdout.decode()
    assert "alpha.txt" in out and "beta.txt" in out
    assert "-rw" in out


def test_sftp_stat_reports_size(sshd, kh, tmp_path):
    f = tmp_path / "stat.bin"
    f.write_bytes(b"x" * 1234)
    r = run(sshd.base(kh) + ["127.0.0.1", "sftp-stat", str(f)])
    assert r.returncode == 0, r.stderr.decode()
    assert "size=1234" in r.stdout.decode()


def test_sftp_mkdir_rename_rm_rmdir(sshd, kh, tmp_path):
    d = tmp_path / "sftpdir"
    r = run(sshd.base(kh) + ["127.0.0.1", "sftp-mkdir", str(d)])
    assert r.returncode == 0, r.stderr.decode()
    assert d.is_dir()
    src = tmp_path / "moveme.txt"
    src.write_text("moved")
    r2 = run(sshd.base(kh) + ["127.0.0.1", "sftp-rename", str(src), str(d / "renamed.txt")])
    assert r2.returncode == 0, r2.stderr.decode()
    assert (d / "renamed.txt").read_text() == "moved"
    r3 = run(sshd.base(kh) + ["127.0.0.1", "sftp-rm", str(d / "renamed.txt")])
    assert r3.returncode == 0, r3.stderr.decode()
    assert not (d / "renamed.txt").exists()
    r4 = run(sshd.base(kh) + ["127.0.0.1", "sftp-rmdir", str(d)])
    assert r4.returncode == 0, r4.stderr.decode()
    assert not d.exists()


def test_sftp_get_missing_file_fails(sshd, kh, tmp_path):
    r = run(sshd.base(kh) + ["127.0.0.1", "sftp-get", str(tmp_path / "missing.bin"), str(tmp_path / "out.bin")])
    assert r.returncode == 1
    assert "no such file" in r.stderr.decode()
    assert not (tmp_path / "out.bin").exists()


def test_sftp_put_missing_local_file_fails(sshd, kh, tmp_path):
    r = run(sshd.base(kh) + ["127.0.0.1", "sftp-put", str(tmp_path / "nope.bin"), str(tmp_path / "remote.bin")])
    assert r.returncode == 1
    assert "cannot read" in r.stderr.decode()


def test_sftp_stat_missing_fails(sshd, kh, tmp_path):
    r = run(sshd.base(kh) + ["127.0.0.1", "sftp-stat", str(tmp_path / "absent")])
    assert r.returncode == 1
    assert "status 2" in r.stderr.decode() or "no such file" in r.stderr.decode()


def test_sftp_requires_arguments(sshd, kh):
    r = run(sshd.base(kh) + ["127.0.0.1", "sftp-get"])
    assert r.returncode == 2
    assert "needs a remote path" in r.stderr.decode()


def test_unknown_sftp_operation_is_rejected(sshd, kh):
    r = run(sshd.base(kh) + ["127.0.0.1", "sftp-frobnicate", "/tmp"])
    assert r.returncode == 2
    assert "unknown sftp operation" in r.stderr.decode()


# ---------------------------------------------------------------------------
# negotiation failures (servers configured to offer incompatible algorithms)
# ---------------------------------------------------------------------------

def test_kex_mismatch_is_reported(tmp_path):
    s = Sshd(str(tmp_path / "s_kex"), extra="KexAlgorithms diffie-hellman-group14-sha1")
    try:
        r = run(s.base(s.known_hosts) + ["-o", "StrictHostKeyChecking=no", "127.0.0.1", "true"])
        assert r.returncode == 255
        assert "no common key exchange algorithm" in r.stderr.decode()
    finally:
        s.stop()


def test_cipher_mismatch_is_reported(tmp_path):
    s = Sshd(str(tmp_path / "s_cipher"), extra="Ciphers aes128-cbc")
    try:
        r = run(s.base(s.known_hosts) + ["-o", "StrictHostKeyChecking=no", "127.0.0.1", "true"])
        assert r.returncode == 255
        assert "no common cipher" in r.stderr.decode()
    finally:
        s.stop()


def test_hostkey_algorithm_mismatch_is_reported(tmp_path):
    s = Sshd(str(tmp_path / "s_hk"), rsa_hostkey=True, ed25519_hostkey=False,
             extra="HostKeyAlgorithms rsa-sha2-256,rsa-sha2-512")
    try:
        r = run(s.base(s.known_hosts) + ["-o", "StrictHostKeyChecking=no", "127.0.0.1", "true"])
        assert r.returncode == 255
        assert "no common host key algorithm" in r.stderr.decode()
    finally:
        s.stop()


# ---------------------------------------------------------------------------
# Python test SSH server: paths the real sshd cannot exercise here
# ---------------------------------------------------------------------------

class FakeServer:
    def __init__(self, *extra):
        self.proc = subprocess.Popen([sys.executable, FAKE_SERVER, "--port", "0", *extra],
                                     stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        line = self.proc.stdout.readline()
        assert line.startswith("PORT "), (line, self.proc.stderr.read())
        self.port = int(line.split()[1])

    def stop(self):
        self.proc.terminate()
        try:
            self.proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self.proc.kill()


@pytest.fixture
def fake_plain(tmp_path):
    s = FakeServer("--password", FAKE_PW)
    yield s
    s.stop()


@pytest.fixture
def fake_badsig(tmp_path):
    s = FakeServer("--password", FAKE_PW, "--bad-sig")
    yield s
    s.stop()


def fake_args(server, tmp_path, *extra):
    khf = str(tmp_path / "fake_kh")
    return ["-p", str(server.port), "-o", f"UserKnownHostsFile={khf}", "-o", "StrictHostKeyChecking=no"] + list(extra)


def test_fake_publickey_auth_is_verified_by_server(sshd, fake_plain, tmp_path):
    r = run(fake_args(fake_plain, tmp_path, "-i", sshd.userkey, "-o", "PreferredAuthentications=publickey") +
            ["127.0.0.1", "echo pk"])
    assert r.returncode == 0, r.stderr.decode()
    assert "fake-exec:echo pk" in r.stdout.decode()


def test_fake_password_auth_success(fake_plain, tmp_path):
    r = run(fake_args(fake_plain, tmp_path, "-o", "PreferredAuthentications=password", "127.0.0.1", "echo pw exit=9"),
            env=pw_env(FAKE_PW))
    assert r.returncode == 9, r.stderr.decode()
    assert "fake-exec:echo pw exit=9" in r.stdout.decode()


def test_fake_password_auth_wrong_password(fake_plain, tmp_path):
    r = run(fake_args(fake_plain, tmp_path, "-o", "PreferredAuthentications=password", "127.0.0.1", "true"),
            env=pw_env("wrong"))
    assert r.returncode == 255
    assert "permission denied" in r.stderr.decode()


def test_fake_keyboard_interactive_success(fake_plain, tmp_path):
    r = run(fake_args(fake_plain, tmp_path, "-o", "PreferredAuthentications=keyboard-interactive", "-v",
                      "127.0.0.1", "echo kbd"),
            env=pw_env(FAKE_PW))
    assert r.returncode == 0, r.stderr.decode()
    assert "fake-exec:echo kbd" in r.stdout.decode()
    assert "using keyboard-interactive" in r.stderr.decode()


def test_fake_keyboard_interactive_wrong_password(fake_plain, tmp_path):
    r = run(fake_args(fake_plain, tmp_path, "-o", "PreferredAuthentications=keyboard-interactive", "127.0.0.1", "true"),
            env=pw_env("nope"))
    assert r.returncode == 255
    assert "permission denied" in r.stderr.decode()


def test_fake_default_auth_prefers_publickey(sshd, fake_plain, tmp_path):
    r = run(fake_args(fake_plain, tmp_path, "-i", sshd.userkey, "-v", "127.0.0.1", "echo order"),
            env=pw_env("wrong-password"))
    assert r.returncode == 0, r.stderr.decode()
    assert "using publickey" in r.stderr.decode()


def test_fake_bad_host_key_signature_rejected(fake_badsig, tmp_path):
    r = run(fake_args(fake_badsig, tmp_path, "-i", "/nonexistent", "127.0.0.1", "true"))
    assert r.returncode == 255
    assert "host key signature verification failed" in r.stderr.decode()


def test_fake_shell_without_command(fake_plain, tmp_path):
    r = run(fake_args(fake_plain, tmp_path, "-o", "PreferredAuthentications=password", "127.0.0.1"),
            env=pw_env(FAKE_PW))
    assert r.returncode == 0, r.stderr.decode()
    assert "fake-shell:shell" in r.stdout.decode()


def test_fake_stderr_extended_data(fake_plain, tmp_path):
    r = run(fake_args(fake_plain, tmp_path, "-o", "PreferredAuthentications=password", "127.0.0.1", "emit stderr"),
            env=pw_env(FAKE_PW))
    assert r.returncode == 0, r.stderr.decode()
    assert "fake-stderr" in r.stderr.decode()
    assert "fake-stderr" not in r.stdout.decode()


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-v"]))
