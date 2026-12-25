# cssh tests

End-to-end and protocol tests for the Modern C+ SSH-2 client `cssh`.

```sh
python3 -m pytest tests/cssh -q        # 52 tests, ~25 s
# or directly:
python3 tests/cssh/test_cssh.py
```

Requirements: macOS (or Linux) with `/usr/sbin/sshd`, `ssh-keygen`, the sftp-server binary and
the built client at `apps/cssh/dist/cssh-macos-arm64` (override with `CSSH_BIN`). Everything runs
on 127.0.0.1 — no external network and no root.

What the suite covers:

- `cssh --selftest` (49 offline vectors: wire format, base64, SHA-256/HMAC-SHA1, X25519 RFC 7748,
  Ed25519 RFC 8032, AES-256-GCM NIST cases, KDF, fingerprints, known_hosts matching, ssh_config
  semantics, private-key parsing, encrypted packet framing round-trip and wrong-key rejection).
- A real local OpenSSH `sshd` started per session in a temp directory (throwaway host/user keys,
  public-key auth only): exec stdout/stderr/exit status/stdin, PTY over a pipe, known_hosts
  accept-new / strict / hashed / changed-key rejection, wrong and missing identities, connection
  refused, DNS failure, `ssh_config` Host blocks with CLI precedence, `-o` options, ProxyJump via
  `direct-tcpip`, and SFTP put/get/ls/stat/mkdir/rename/rm/rmdir with a 150 KB payload.
- Negotiation failures using extra sshd instances that offer only incompatible algorithms
  (old KEX, CBC cipher, RSA-only host keys), a non-SSH TCP server, and a bad host-key signature.
- `ssh_test_server.py` — a minimal Python SSH-2 server (curve25519 + ssh-ed25519 + AES-256-GCM via
  libcrypto ctypes) used to exercise keyboard-interactive success/failure, password success/failure,
  independent verification of the client's publickey signature, and stderr extended data.
