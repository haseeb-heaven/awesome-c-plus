#!/usr/bin/env python3
"""cssh benchmark: session setup, exec round-trip and encrypted transfer.

Measures cssh against the system OpenSSH client (`ssh` / `scp`) on the same
localhost sshd (curve25519-sha256, ssh-ed25519, aes256-gcm@openssh.com for
cssh; OpenSSH negotiates its own defaults for the baseline). Zero external
network: everything runs on 127.0.0.1.

Usage:
    python3 benchmarks/cssh/bench.py [--iterations N] [--json out.json]
"""
import argparse
import json
import os
import shutil
import socket
import statistics
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
CSSH = os.environ.get("CSSH_BIN") or os.path.join(ROOT, "apps", "cssh", "dist", "cssh-macos-arm64")
SSH = os.environ.get("SSH_BIN") or shutil.which("ssh") or "/usr/bin/ssh"
SCP = os.environ.get("SCP_BIN") or shutil.which("scp") or "/usr/bin/scp"
SSHD = os.environ.get("SSHD_BIN") or "/usr/sbin/sshd"
SSH_KEYGEN = shutil.which("ssh-keygen") or "/usr/bin/ssh-keygen"
SFTP_SERVER = "/usr/libexec/sftp-server" if os.path.exists("/usr/libexec/sftp-server") else "/usr/lib/openssh/sftp-server"


def free_port():
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    p = s.getsockname()[1]
    s.close()
    return p


class Sshd:
    def __init__(self, root):
        self.root = root
        self.port = free_port()
        keygen = lambda name: subprocess.run([SSH_KEYGEN, "-q", "-t", "ed25519", "-N", "", "-f", os.path.join(root, name)],
                                             check=True, capture_output=True)
        keygen("hostkey")
        keygen("userkey")
        self.key = os.path.join(root, "userkey")
        self.kh = os.path.join(root, "known_hosts")
        auth = os.path.join(root, "authorized_keys")
        shutil.copy(self.key + ".pub", auth)
        os.chmod(auth, 0o600)
        self.pidfile = os.path.join(root, "sshd.pid")
        cfg = os.path.join(root, "sshd_config")
        with open(cfg, "w") as f:
            f.write("\n".join([
                f"Port {self.port}",
                "ListenAddress 127.0.0.1",
                f"HostKey {os.path.join(root, 'hostkey')}",
                f"PidFile {self.pidfile}",
                f"AuthorizedKeysFile {auth}",
                "PasswordAuthentication no",
                "KbdInteractiveAuthentication no",
                "UsePAM no",
                "StrictModes no",
                "PermitRootLogin no",
                f"Subsystem sftp {SFTP_SERVER}",
                "LogLevel ERROR",
            ]) + "\n")
        subprocess.run([SSHD, "-f", cfg], check=True, capture_output=True)
        deadline = time.time() + 8
        while time.time() < deadline:
            try:
                s = socket.create_connection(("127.0.0.1", self.port), timeout=0.5)
                s.close()
                return
            except OSError:
                time.sleep(0.05)
        raise RuntimeError("sshd did not start")

    def stop(self):
        try:
            pid = int(open(self.pidfile).read().strip())
            os.kill(pid, 15)
        except (OSError, ValueError):
            pass


def stats(samples):
    s = sorted(samples)
    n = len(s)
    med = statistics.median(s)
    return {
        "n": n,
        "median_ms": round(med * 1000, 3),
        "mean_ms": round(statistics.mean(s) * 1000, 3),
        "p95_ms": round(s[min(n - 1, int(0.95 * n))] * 1000, 3),
        "min_ms": round(s[0] * 1000, 3),
        "max_ms": round(s[-1] * 1000, 3),
    }


def timeit(cmd, iterations, check_output=None):
    samples = []
    for _ in range(iterations):
        t0 = time.perf_counter()
        r = subprocess.run(cmd, capture_output=True)
        dt = time.perf_counter() - t0
        if r.returncode != 0:
            raise RuntimeError(f"command failed ({r.returncode}): {cmd}\n{r.stderr.decode()[:500]}")
        if check_output is not None and len(r.stdout) != check_output:
            raise RuntimeError(f"unexpected output size {len(r.stdout)} != {check_output}")
        samples.append(dt)
    return stats(samples)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--iterations", type=int, default=15)
    ap.add_argument("--json", default=None)
    args = ap.parse_args()
    iters = args.iterations
    results = {"platform": subprocess.run(["uname", "-sm"], capture_output=True, text=True).stdout.strip(),
               "iterations": iters, "cssh_binary_bytes": os.path.getsize(CSSH)}
    tmp = tempfile.mkdtemp(prefix="cssh-bench-")
    sshd = Sshd(tmp)
    try:
        cssh_base = [CSSH, "-p", str(sshd.port), "-i", sshd.key, "-o", f"UserKnownHostsFile={sshd.kh}"]
        ssh_base = [SSH, "-p", str(sshd.port), "-i", sshd.key, "-o", f"UserKnownHostsFile={sshd.kh}",
                    "-o", "LogLevel=ERROR", "-o", "IdentitiesOnly=yes"]
        # warm up + record the host key once
        subprocess.run(cssh_base + ["127.0.0.1", "true"], check=True, capture_output=True)
        results["selftest"] = timeit([CSSH, "--selftest", "--quiet"], max(3, iters // 3))
        results["cssh_connect_exec_true"] = timeit(cssh_base + ["127.0.0.1", "true"], iters)
        results["openssh_connect_exec_true"] = timeit(ssh_base + ["127.0.0.1", "true"], iters)
        results["cssh_exec_echo"] = timeit(cssh_base + ["127.0.0.1", "echo benchmark"], iters)
        results["openssh_exec_echo"] = timeit(ssh_base + ["127.0.0.1", "echo benchmark"], iters)

        # 8 MiB transfer through the sftp subsystem
        size = 8 * 1024 * 1024
        payload = os.path.join(tmp, "payload.bin")
        with open(payload, "wb") as f:
            f.write(os.urandom(size))
        dst = os.path.join(tmp, "cssh_down.bin")
        src = os.path.join(tmp, "cssh_up.bin")
        cssh_get = timeit(cssh_base + ["127.0.0.1", "sftp-get", payload, dst], max(3, iters // 3))
        cssh_get["mib_per_s"] = round((size / 1048576) / (cssh_get["median_ms"] / 1000), 1)
        cssh_put = timeit(cssh_base + ["127.0.0.1", "sftp-put", payload, src], max(3, iters // 3))
        cssh_put["mib_per_s"] = round((size / 1048576) / (cssh_put["median_ms"] / 1000), 1)
        results["cssh_sftp_get_8mib"] = cssh_get
        results["cssh_sftp_put_8mib"] = cssh_put
        for label, remote_name in (("cssh", payload), ("openssh", payload)):
            pass
        scp_dst = os.path.join(tmp, "scp_down.bin")
        scp_get = timeit([SCP, "-q", "-P", str(sshd.port), "-i", sshd.key,
                          "-o", f"UserKnownHostsFile={sshd.kh}", "-o", "LogLevel=ERROR", "-o", "IdentitiesOnly=yes",
                          "127.0.0.1:" + payload, scp_dst], max(3, iters // 3))
        scp_get["mib_per_s"] = round((size / 1048576) / (scp_get["median_ms"] / 1000), 1)
        results["openssh_scp_get_8mib"] = scp_get

        # remote byte stream (cat) to /dev/null, 8 MiB
        results["cssh_cat_8mib"] = timeit(cssh_base + ["127.0.0.1", f"cat {payload}"], max(3, iters // 3), check_output=size)
        results["cssh_cat_8mib"]["mib_per_s"] = round((size / 1048576) / (results["cssh_cat_8mib"]["median_ms"] / 1000), 1)
        results["openssh_cat_8mib"] = timeit(ssh_base + ["127.0.0.1", f"cat {payload}"], max(3, iters // 3), check_output=size)
        results["openssh_cat_8mib"]["mib_per_s"] = round((size / 1048576) / (results["openssh_cat_8mib"]["median_ms"] / 1000), 1)

        # record the algorithms cssh negotiated
        v = subprocess.run(cssh_base + ["-v", "127.0.0.1", "true"], capture_output=True, text=True)
        for line in v.stderr.splitlines():
            if line.startswith("debug: kex:"):
                results["negotiated"] = line.split("debug: ", 1)[1]
    finally:
        sshd.stop()
        shutil.rmtree(tmp, ignore_errors=True)

    print(f"cssh benchmark on {results['platform']}  (iterations={iters}, cssh binary {results['cssh_binary_bytes']} bytes)")
    if "negotiated" in results:
        print(f"negotiated: {results['negotiated']}")
    rows = [
        ("selftest (49 vectors)", "selftest"),
        ("cssh connect+auth+exec true", "cssh_connect_exec_true"),
        ("OpenSSH ssh connect+auth+exec true", "openssh_connect_exec_true"),
        ("cssh exec echo", "cssh_exec_echo"),
        ("OpenSSH ssh exec echo", "openssh_exec_echo"),
        ("cssh sftp-get 8 MiB", "cssh_sftp_get_8mib"),
        ("cssh sftp-put 8 MiB", "cssh_sftp_put_8mib"),
        ("OpenSSH scp 8 MiB", "openssh_scp_get_8mib"),
        ("cssh cat 8 MiB", "cssh_cat_8mib"),
        ("OpenSSH ssh cat 8 MiB", "openssh_cat_8mib"),
    ]
    print(f"{'benchmark':38s} {'median':>10s} {'mean':>10s} {'p95':>10s} {'MiB/s':>8s}")
    for label, key in rows:
        r = results[key]
        mib = f"{r['mib_per_s']:.1f}" if "mib_per_s" in r else "-"
        print(f"{label:38s} {r['median_ms']:8.2f}ms {r['mean_ms']:8.2f}ms {r['p95_ms']:8.2f}ms {mib:>8s}")
    if args.json:
        with open(args.json, "w") as f:
            json.dump(results, f, indent=2)
        print(f"wrote {args.json}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
