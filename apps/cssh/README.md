# cssh — SSH-2 client and transport in Modern C+

`cssh` is a real SSH-2 client written in Modern C+ (`.cp` + `.hp` modules, default safe mode, no
`--legacy-c`). It speaks the SSH-2 transport, authenticates with ed25519 public keys,
keyboard-interactive or password, runs interactive PTY shells or remote commands, copies files over
the SFTP v3 subsystem, verifies host keys against `known_hosts` and reads an `~/.ssh/config` subset
including `ProxyJump`. All cryptography comes from OpenSSL's `libcrypto` through the C ABI; the
protocol engine (packet framing, key exchange, user authentication, channels, SFTP) is implemented
in C+.

![cssh terminal session](../../docs/screenshots/cssh/session.png)

## Why C+

- The SSH wire format is byte-exact, bounds-checked parsing — a natural fit for C+ safe mode: the
  reader (`struct Rd`) refuses short reads, the packet layer validates every length before
  allocating, and `CPLUS_NULLABLE` marks the few pointers that may be null.
- OpenSSL through the C ABI keeps the trust boundary small: C+ owns the state machine, the C
  library owns the primitives (X25519, Ed25519, AES-GCM, SHA-256, HMAC-SHA1, CSPRNG).
- A complete release build is a 190 KiB single binary that links only `libcrypto`.

## What it does

| Area | Implemented |
| --- | --- |
| Transport | version exchange (banner tolerant), KEXINIT negotiation, `curve25519-sha256` (`@libssh.org` alias), host key `ssh-ed25519` with signature verification, `aes256-gcm@openssh.com` / `aes128-gcm@openssh.com` AEAD packets (RFC 5647 / OpenSSH framing: 4-byte length as AAD, 12-byte nonce from KDF + 64-bit invocation counter), strict padding/length checks, sequence-number maintenance |
| Key exchange | exchange hash `H = SHA256(V_C‖V_S‖I_C‖I_S‖K_S‖Q_C‖Q_S‖mpint(K))`, `mpint` leading-zero/high-bit handling, session id fixed at the first KEX, KDF letters A–D (IVs and keys per direction) |
| User authentication | `publickey` with ed25519 OpenSSH (`openssh-key-v1`, unencrypted) private keys — query then signed request; `keyboard-interactive` (one or more prompts, answers to non-echo prompts); `password`. Methods are tried in `PreferredAuthentications` order and filtered by what the server says it allows |
| Sessions | `session` channel, `pty-req` (TERM, size, tty speeds), `shell`, `exec`, `window-change` on `SIGWINCH`, local raw-mode terminal with termios restore, channel window flow control in both directions, `exit-status` / `exit-signal`, separate stderr (`SSH_MSG_CHANNEL_EXTENDED_DATA`), EOF on stdin close |
| Host keys | `known_hosts` reader/writer: plain host, `[host]:port`, wildcard patterns, negation, hashed `|1|salt|hash` (HMAC-SHA1) entries, `@`-marker lines skipped; `StrictHostKeyChecking=accept-new` (default, TOFU) / `yes` / `no`; `HashKnownHosts=yes` writes hashed entries; changed keys are always rejected |
| Config | `~/.ssh/config` subset with `Host` glob blocks and `!negation`, first-value-wins: `HostName`, `User`, `Port`, `IdentityFile` (repeatable, `~` expanded), `ProxyJump`, `StrictHostKeyChecking`, `UserKnownHostsFile`, `HashKnownHosts`, `ConnectTimeout`, `BatchMode`, `PreferredAuthentications`, `PubkeyAuthentication`, `PasswordAuthentication`, `KbdInteractiveAuthentication`/`ChallengeResponseAuthentication`, `IdentitiesOnly`; `-o Key=Value` overrides |
| ProxyJump | `direct-tcpip` channel through one or more jump hosts (comma chain); the next SSH connection runs inside the channel with its own KEX, host key check and authentication |
| Files | SFTP v3 subsystem client: `sftp-ls`, `sftp-stat`, `sftp-get`, `sftp-put`, `sftp-mkdir`, `sftp-rm`, `sftp-rmdir`, `sftp-rename`; 32 KiB read/write chunks, 2 MiB channel window |
| Ops | `--help`, `--version`, `--selftest` (49 offline vector tests), `-v` protocol diagnostics, `-q`, exit codes (remote exit status for `exec`, 255 for SSH/connection errors, 2 for usage errors), `CSSH_PASSWORD` or `/dev/tty` prompt for password methods |

## Compatibility matrix

Honest coverage against OpenSSH 10.5 (the server used for the integration tests).

| Feature | Status | Notes |
| --- | --- | --- |
| `curve25519-sha256`, `curve25519-sha256@libssh.org` | ✅ | RFC 8731; tested against OpenSSH 10.5 |
| `ssh-ed25519` host keys | ✅ | signature verified before any auth |
| `aes256-gcm@openssh.com`, `aes128-gcm@openssh.com` | ✅ | AEAD, no separate MAC |
| `publickey` (ed25519) | ✅ | unencrypted `openssh-key-v1` keys only |
| `keyboard-interactive` | ✅ | non-echo prompts answered with the password |
| `password` | ✅ | `CSSH_PASSWORD`, `--password`, or `/dev/tty` prompt |
| PTY shell, `exec`, `window-change`, exit status, stderr | ✅ | interactive shell verified through a real PTY |
| SFTP v3 lite (`ls`, `stat`, `get`, `put`, `mkdir`, `rm`, `rmdir`, `rename`) | ✅ | no resume, symlink/glob/chmod support |
| `known_hosts` (plain, wildcard, hashed) | ✅ | `@revoked` / `@cert-authority` lines are ignored, not enforced |
| `~/.ssh/config` subset | ✅ | options outside the listed set are parsed and ignored; `Include` is not supported |
| `ProxyJump` | ✅ | single or comma chain; jump hosts use the destination's identity list, known_hosts and user (unless `user@` is given) |
| `ssh-agent`, certificates, `ProxyCommand`, `LocalForward`/`RemoteForward` | ❌ | not implemented |
| RSA / ECDSA / DSA keys, FIDO keys | ❌ | ed25519 only |
| Encrypted private keys | ❌ | error: identity not usable; decrypt with `ssh-keygen -p -N ''` |
| ChaCha20-Poly1305, CBC ciphers, ETM MACs | ❌ | AES-GCM only |
| Older KEX (DH groups, ECDH NIST) | ❌ | curve25519 only |
| Rekeying | ❌ | a server-initiated `KEXINIT` is reported as an error (OpenSSH rekeys after 1 GiB / 1 h of traffic by default) |
| Compression | ❌ | `none` only |
| Server-initiated channels, `env`, `signal` | ❌ | refused with `CHANNEL_OPEN_FAILURE` / `CHANNEL_FAILURE` |
| `ServerAliveInterval` keepalives | ❌ | accepted in config, not acted on |
| Windows | ❌ | POSIX sockets/termios/poll; `build.ps1` explains and fails fast |
| Server mode (`sshd`) | ❌ | client only |

## Build and run

Requires the C+ compiler (`c+` 0.3.3-alpha) and OpenSSL 3 (`libcrypto` + headers).

```sh
# macOS:  brew install openssl@3     (auto-detected in /opt/homebrew or /usr/local)
# Linux:  sudo apt install libssl-dev (auto-detected in /usr)
bash apps/cssh/build.sh            # -> apps/cssh/bin/cssh, apps/cssh/dist/cssh-macos-arm64
apps/cssh/bin/cssh --version
apps/cssh/bin/cssh --selftest
```

`OPENSSL_PREFIX=/path/to/prefix` overrides the OpenSSL location. Windows is not supported:
`build.ps1` exits with the reason instead of producing a broken binary.

## Usage

```sh
# run a remote command; the remote exit status becomes cssh's exit status
cssh -p 2222 -i ~/.ssh/id_ed25519 deploy@server.example 'uname -sr; uptime'

# interactive shell over a PTY (raw mode, window-change on resize)
cssh deploy@server.example

# verbose protocol trace (negotiated algorithms, host key fingerprint, auth method)
cssh -v deploy@server.example 'hostname'

# host key policies and a fresh known_hosts file
cssh -o UserKnownHostsFile=/tmp/kh -o StrictHostKeyChecking=accept-new host 'id'
cssh -o StrictHostKeyChecking=yes host 'id'

# jump host, config file, -o overrides
cssh -J bastion@jump.example:2200 internal.example 'ls /srv'
cssh -F ~/.ssh/config web1

# files over SFTP
cssh deploy@host sftp-ls /srv/release
cssh deploy@host sftp-stat /srv/release/app.tar.gz
cssh deploy@host sftp-put ./app.tar.gz /srv/release/app.tar.gz
cssh deploy@host sftp-get /srv/release/app.tar.gz ./downloaded.tar.gz
cssh deploy@host sftp-mkdir /srv/release/old
cssh deploy@host sftp-rename /srv/release/app.tar.gz /srv/release/old/app.tar.gz
cssh deploy@host sftp-rm /srv/release/old/app.tar.gz
cssh deploy@host sftp-rmdir /srv/release/old
```

`user@host` may also be given through a `Host` block (`HostName`/`User`/`Port`), and password-based
methods read `CSSH_PASSWORD` or prompt on `/dev/tty` when stdin is a terminal and `BatchMode` is off.

## Source layout

```
apps/cssh/src/
  cssh.cp            CLI, option parsing, config resolution, interactive/exec loop, SFTP commands, selftest driver
  cssh_util.hp       byte buffer, wire reader, base64/hex, glob, path helpers
  cssh_crypto.hp     OpenSSL C ABI wrappers: SHA-256/SHA-1/HMAC-SHA1, X25519, Ed25519, AES-GCM, CSPRNG
  cssh_keys.hp       openssh-key-v1 ed25519 key parsing, public key blobs, fingerprints, host-signature verification
  cssh_known.hp      known_hosts matching/append (plain, port, wildcard, hashed)
  cssh_config.hp     ~/.ssh/config subset and option state
  cssh_transport.hp  version exchange, KEX, packet framing/encryption, KEXINIT, channels, flow control, proxy streams
  cssh_session.hp    TCP connect, handshake, userauth, pty/shell/exec/subsystem, direct-tcpip
  cssh_sftp.hp       SFTP v3 lite client
  cssh_selftest.hp   49 offline tests (wire, base64, vectors, KDF, known_hosts, config, key parsing, framing)
tests/cssh/            pytest suite (52 tests) + ssh_test_server.py
benchmarks/cssh/       bench.py, results.md, results.json
docs/screenshots/cssh/ session.png, session.txt
```

## Tests

```sh
python3 -m pytest tests/cssh -q        # 52 tests, ~25 s, all local
```

- **Unit / vector tests**: `cssh --selftest` — RFC 7748 X25519 keys and shared secret, RFC 8032 Ed25519
  signature, NIST AES-256-GCM cases 13/14, SHA-256 and HMAC-SHA1 vectors, KDF digest, wire
  encode/decode round-trip and mpint rules, base64, glob, known_hosts matching (plain, port,
  wildcard, hashed, changed), ssh_config semantics, private-key parsing and corrupted-key rejection,
  and an encrypted packet round-trip over a socketpair including wrong-key rejection.
- **Integration tests** against a real local OpenSSH `sshd` launched by the suite (throwaway keys,
  public-key auth only): exec stdout/stderr/exit status/stdin, PTY shell, `-T`, known_hosts TOFU
  and strict modes, changed key rejection, hashed known_hosts, wrong/missing identity, connection
  refused, DNS failure, `ssh_config` blocks and precedence, `-o` options, a real ProxyJump through
  the same sshd, SFTP put/get/ls/stat/mkdir/rename/rm/rmdir round-trips with a 150 KB payload.
- **Negative tests**: changed host key, strict-unknown host, wrong identity, disallowed auth
  methods, missing local/remote files, malformed SFTP, servers that only offer incompatible KEX /
  cipher / host-key algorithms, a non-SSH TCP server, a host key with a corrupted signature, and a
  packet encrypted with the wrong key.
- **Protocol-path tests** with `tests/cssh/ssh_test_server.py` (a small Python SSH-2 server that
  uses libcrypto through ctypes): keyboard-interactive success and failure, password success and
  failure, independent verification of the client's publickey signature, a deliberately invalid
  host-key signature, shell without a command and stderr extended data.

`tests/cssh/README.md` has the details.

## Benchmark

Measured on this Apple Silicon MacBook Pro (Darwin arm64) with `benchmarks/cssh/bench.py`, 15
iterations for session tests and 5 for transfers, against the same local `sshd`; the baseline is
the system OpenSSH client (`ssh` / `scp`) doing the same work. Full table and method:
[benchmarks/cssh/results.md](../../benchmarks/cssh/results.md).

| Workload | cssh | OpenSSH baseline | Verdict |
| --- | --- | --- | --- |
| connect + auth + `exec true` | **100.92 ms** median | `ssh` 139.08 ms | 1.38× faster |
| `exec echo benchmark` | **111.86 ms** median | `ssh` 159.12 ms | 1.42× faster |
| 8 MiB `sftp-get` | **237.56 ms** (33.7 MiB/s) | `scp` 940.56 ms (8.5 MiB/s) | 3.96× faster |
| 8 MiB `cat` stream | **254.21 ms** (31.5 MiB/s) | `ssh` 990.92 ms (8.1 MiB/s) | 3.90× faster |
| `--selftest` (49 vectors) | **14.63 ms** | — | — |

Negotiated algorithms for these runs: `curve25519-sha256`, `ssh-ed25519`,
`aes256-gcm@openssh.com` in both directions. Binary size: 194,232 bytes.

## Limitations

The gaps in the compatibility matrix are the honest boundary of this release: no RSA/ECDSA keys, no
encrypted private keys, no ssh-agent, no chacha20-poly1305/CBC, no rekeying, no compression, no
port forwarding and no Windows build. Host key verification is TOFU by default (`accept-new`);
use `StrictHostKeyChecking=yes` with a pre-populated `known_hosts` for unattended use.
