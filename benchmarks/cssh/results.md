# cssh benchmark results

Measured on this Apple Silicon MacBook Pro (**Darwin arm64**, macOS 27.2.1) with the release build
`apps/cssh/dist/cssh-macos-arm64` (194,232 bytes), C+ 0.3.3-alpha, OpenSSL 3 (`/opt/homebrew`).

```sh
python3 benchmarks/cssh/bench.py --iterations 15 --json benchmarks/cssh/results.json
```

Method: `bench.py` starts a throwaway `sshd` on 127.0.0.1 (curve25519-sha256, ssh-ed25519,
public-key auth) and times complete client invocations with `time.perf_counter()` around
`subprocess.run`. Session tests use 15 iterations; transfer tests (8 MiB payload) use 5. The
baseline is the system OpenSSH client (`ssh` / `scp`, IdentitiesOnly, same sshd) doing the same
work. Medians are reported; p95 shows the tail.

Negotiated by cssh for every run:
`kex: algorithm curve25519-sha256, host key ssh-ed25519, cipher c2s aes256-gcm@openssh.com / s2c aes256-gcm@openssh.com`.

| Workload | Median | Mean | p95 | Min | Throughput | OpenSSH baseline (median) | Ratio |
| --- | --- | --- | --- | --- | --- | --- | --- |
| `--selftest` (49 vectors) | 14.63 ms | 14.82 ms | 20.65 ms | 10.95 ms | — | — | — |
| connect + auth + `exec true` | **100.92 ms** | 103.33 ms | 154.62 ms | 78.06 ms | — | `ssh` 139.08 ms | 1.38× faster |
| `exec echo benchmark` | **111.86 ms** | 141.34 ms | 358.72 ms | 87.03 ms | — | `ssh` 159.12 ms | 1.42× faster |
| 8 MiB `sftp-get` | **237.56 ms** | 250.01 ms | 373.98 ms | 130.85 ms | 33.7 MiB/s | `scp` 940.56 ms (8.5 MiB/s) | 3.96× faster |
| 8 MiB `sftp-put` | **239.84 ms** | 243.04 ms | 348.55 ms | 184.23 ms | 33.4 MiB/s | — | — |
| 8 MiB `cat` stream | **254.21 ms** | 253.23 ms | 369.71 ms | 106.19 ms | 31.5 MiB/s | `ssh` 990.92 ms (8.1 MiB/s) | 3.90× faster |

Notes:

- The process-spawn cost (client + sshd child fork/exec + key exchange) dominates the
  connect/exec numbers; cssh's slimmer code path is consistently ~35–45 ms quicker than `ssh` here.
- The 8 MiB transfer numbers are loopback AES-256-GCM throughput including channel round trips and
  SFTP request framing; the OpenSSH baseline negotiated its own default algorithms (chacha20 or
  aes-gcm depending on the server) and was measured at the same time on the same machine.
- These are local-host numbers: on a real network the handshake and transfer are dominated by
  latency and bandwidth, not by the client.
