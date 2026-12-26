#!/usr/bin/env python3
"""Minimal SSH-2 test server for the cssh test suite.

Speaks curve25519-sha256 + ssh-ed25519 + aes256-gcm@openssh.com through
libcrypto (ctypes). It exists to exercise client code paths a real OpenSSH
server cannot easily be configured for on an unprivileged developer machine:
keyboard-interactive and password success, a deliberately invalid host-key
signature, and independent verification of the client's publickey signatures.

Usage:
    python3 ssh_test_server.py --port 0 [--password SECRET] [--bad-sig]
                               [--accept-kex bogus] [--one-shot]
Prints "PORT <n>" on stdout once listening.
"""
import argparse
import base64
import ctypes
import ctypes.util
import hashlib
import os
import socket
import struct
import sys

# --------------------------------------------------------------------------
# libcrypto bindings
# --------------------------------------------------------------------------

def _load_crypto():
    names = []
    env = os.environ.get("LIBCRYPTO_PATH")
    if env:
        names.append(env)
    names += [
        "/opt/homebrew/lib/libcrypto.dylib",
        "/opt/homebrew/opt/openssl@3/lib/libcrypto.dylib",
        "/usr/local/lib/libcrypto.dylib",
        "libcrypto.so.3",
        "libcrypto.so",
    ]
    found = ctypes.util.find_library("crypto")
    if found:
        names.append(found)
    for n in names:
        try:
            return ctypes.CDLL(n)
        except OSError:
            continue
    raise RuntimeError("libcrypto not found (set LIBCRYPTO_PATH)")


lib = _load_crypto()
c_void_p = ctypes.c_void_p
c_int = ctypes.c_int
c_char_p = ctypes.c_char_p
c_ubyte_p = ctypes.POINTER(ctypes.c_ubyte)
byref = ctypes.byref

lib.OBJ_txt2nid.argtypes = [c_char_p]
lib.OBJ_txt2nid.restype = c_int
NID_X25519 = lib.OBJ_txt2nid(b"X25519")
NID_ED25519 = lib.OBJ_txt2nid(b"ED25519")

lib.EVP_PKEY_CTX_new_id.argtypes = [c_int, c_void_p]
lib.EVP_PKEY_CTX_new_id.restype = c_void_p
lib.EVP_PKEY_CTX_new.argtypes = [c_void_p, c_void_p]
lib.EVP_PKEY_CTX_new.restype = c_void_p
lib.EVP_PKEY_CTX_free.argtypes = [c_void_p]
lib.EVP_PKEY_free.argtypes = [c_void_p]
lib.EVP_PKEY_keygen_init.argtypes = [c_void_p]
lib.EVP_PKEY_keygen.argtypes = [c_void_p, ctypes.POINTER(c_void_p)]
lib.EVP_PKEY_get_raw_public_key.argtypes = [c_void_p, c_void_p, ctypes.POINTER(ctypes.c_size_t)]
lib.EVP_PKEY_get_raw_private_key.argtypes = [c_void_p, c_void_p, ctypes.POINTER(ctypes.c_size_t)]
lib.EVP_PKEY_new_raw_private_key.argtypes = [c_int, c_void_p, c_char_p, ctypes.c_size_t]
lib.EVP_PKEY_new_raw_private_key.restype = c_void_p
lib.EVP_PKEY_new_raw_public_key.argtypes = [c_int, c_void_p, c_char_p, ctypes.c_size_t]
lib.EVP_PKEY_new_raw_public_key.restype = c_void_p
lib.EVP_PKEY_derive_init.argtypes = [c_void_p]
lib.EVP_PKEY_derive_set_peer.argtypes = [c_void_p, c_void_p]
lib.EVP_PKEY_derive.argtypes = [c_void_p, c_void_p, ctypes.POINTER(ctypes.c_size_t)]

lib.EVP_MD_CTX_new.restype = c_void_p
lib.EVP_MD_CTX_free.argtypes = [c_void_p]
lib.EVP_DigestSignInit.argtypes = [c_void_p, c_void_p, c_void_p, c_void_p, c_void_p]
lib.EVP_DigestSign.argtypes = [c_void_p, c_void_p, ctypes.POINTER(ctypes.c_size_t), c_void_p, ctypes.c_size_t]
lib.EVP_DigestVerifyInit.argtypes = [c_void_p, c_void_p, c_void_p, c_void_p, c_void_p]
lib.EVP_DigestVerify.argtypes = [c_void_p, c_void_p, ctypes.c_size_t, c_void_p, ctypes.c_size_t]

lib.EVP_CIPHER_CTX_new.restype = c_void_p
lib.EVP_CIPHER_CTX_free.argtypes = [c_void_p]
lib.EVP_aes_256_gcm.restype = c_void_p
lib.EVP_aes_128_gcm.restype = c_void_p
lib.EVP_EncryptInit_ex.argtypes = [c_void_p, c_void_p, c_void_p, c_void_p, c_void_p]
lib.EVP_DecryptInit_ex.argtypes = [c_void_p, c_void_p, c_void_p, c_void_p, c_void_p]
lib.EVP_EncryptUpdate.argtypes = [c_void_p, c_void_p, ctypes.POINTER(c_int), c_void_p, c_int]
lib.EVP_DecryptUpdate.argtypes = [c_void_p, c_void_p, ctypes.POINTER(c_int), c_void_p, c_int]
lib.EVP_EncryptFinal_ex.argtypes = [c_void_p, c_void_p, ctypes.POINTER(c_int)]
lib.EVP_DecryptFinal_ex.argtypes = [c_void_p, c_void_p, ctypes.POINTER(c_int)]
lib.EVP_CIPHER_CTX_ctrl.argtypes = [c_void_p, c_int, c_int, c_void_p]

EVP_CTRL_GCM_SET_IVLEN = 0x9
EVP_CTRL_GCM_GET_TAG = 0x10
EVP_CTRL_GCM_SET_TAG = 0x11


def x25519_generate():
    ctx = lib.EVP_PKEY_CTX_new_id(NID_X25519, None)
    assert ctx, "EVP_PKEY_CTX_new_id"
    assert lib.EVP_PKEY_keygen_init(ctx) == 1
    pkey = c_void_p()
    assert lib.EVP_PKEY_keygen(ctx, byref(pkey)) == 1
    lib.EVP_PKEY_CTX_free(ctx)
    pub = ctypes.create_string_buffer(32)
    ln = ctypes.c_size_t(32)
    assert lib.EVP_PKEY_get_raw_public_key(pkey, pub, byref(ln)) == 1 and ln.value == 32
    priv = ctypes.create_string_buffer(32)
    ln2 = ctypes.c_size_t(32)
    assert lib.EVP_PKEY_get_raw_private_key(pkey, priv, byref(ln2)) == 1 and ln2.value == 32
    lib.EVP_PKEY_free(pkey)
    return priv.raw, pub.raw


def x25519_shared(priv, peer_pub):
    sk = lib.EVP_PKEY_new_raw_private_key(NID_X25519, None, priv, 32)
    pk = lib.EVP_PKEY_new_raw_public_key(NID_X25519, None, peer_pub, 32)
    ctx = lib.EVP_PKEY_CTX_new(sk, None)
    assert lib.EVP_PKEY_derive_init(ctx) == 1
    assert lib.EVP_PKEY_derive_set_peer(ctx, pk) == 1
    out = ctypes.create_string_buffer(32)
    ln = ctypes.c_size_t(32)
    assert lib.EVP_PKEY_derive(ctx, out, byref(ln)) == 1 and ln.value == 32
    lib.EVP_PKEY_CTX_free(ctx)
    lib.EVP_PKEY_free(sk)
    lib.EVP_PKEY_free(pk)
    return out.raw


def ed25519_pub(seed):
    pk = lib.EVP_PKEY_new_raw_private_key(NID_ED25519, None, seed, 32)
    out = ctypes.create_string_buffer(32)
    ln = ctypes.c_size_t(32)
    assert lib.EVP_PKEY_get_raw_public_key(pk, out, byref(ln)) == 1 and ln.value == 32
    lib.EVP_PKEY_free(pk)
    return out.raw


def ed25519_sign(seed, msg):
    pk = lib.EVP_PKEY_new_raw_private_key(NID_ED25519, None, seed, 32)
    md = lib.EVP_MD_CTX_new()
    assert lib.EVP_DigestSignInit(md, None, None, None, pk) == 1
    sig = ctypes.create_string_buffer(64)
    ln = ctypes.c_size_t(64)
    assert lib.EVP_DigestSign(md, sig, byref(ln), msg, len(msg)) == 1 and ln.value == 64
    lib.EVP_MD_CTX_free(md)
    lib.EVP_PKEY_free(pk)
    return sig.raw


def ed25519_verify(pub, msg, sig):
    pk = lib.EVP_PKEY_new_raw_public_key(NID_ED25519, None, pub, 32)
    md = lib.EVP_MD_CTX_new()
    ok = lib.EVP_DigestVerifyInit(md, None, None, None, pk) == 1
    if ok:
        ok = lib.EVP_DigestVerify(md, sig, len(sig), msg, len(msg)) == 1
    lib.EVP_MD_CTX_free(md)
    lib.EVP_PKEY_free(pk)
    return ok


def gcm_encrypt(key, iv, aad, pt):
    ctx = lib.EVP_CIPHER_CTX_new()
    cipher = lib.EVP_aes_256_gcm() if len(key) == 32 else lib.EVP_aes_128_gcm()
    assert lib.EVP_EncryptInit_ex(ctx, cipher, None, None, None) == 1
    assert lib.EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, None) == 1
    assert lib.EVP_EncryptInit_ex(ctx, None, None, key, iv) == 1
    outl = c_int(0)
    if aad:
        assert lib.EVP_EncryptUpdate(ctx, None, byref(outl), aad, len(aad)) == 1
    out = ctypes.create_string_buffer(len(pt) + 32)
    total = 0
    if pt:
        assert lib.EVP_EncryptUpdate(ctx, out, byref(outl), pt, len(pt)) == 1
        total += outl.value
    tail = ctypes.create_string_buffer(32)
    assert lib.EVP_EncryptFinal_ex(ctx, tail, byref(outl)) == 1
    ct = out.raw[:total] + tail.raw[:outl.value]
    tag = ctypes.create_string_buffer(16)
    assert lib.EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_GET_TAG, 16, tag) == 1
    lib.EVP_CIPHER_CTX_free(ctx)
    return ct, tag.raw


def gcm_decrypt(key, iv, aad, ct, tag):
    ctx = lib.EVP_CIPHER_CTX_new()
    cipher = lib.EVP_aes_256_gcm() if len(key) == 32 else lib.EVP_aes_128_gcm()
    assert lib.EVP_DecryptInit_ex(ctx, cipher, None, None, None) == 1
    assert lib.EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_IVLEN, 12, None) == 1
    assert lib.EVP_DecryptInit_ex(ctx, None, None, key, iv) == 1
    outl = c_int(0)
    if aad:
        assert lib.EVP_DecryptUpdate(ctx, None, byref(outl), aad, len(aad)) == 1
    out = ctypes.create_string_buffer(len(ct) + 32)
    total = 0
    if ct:
        assert lib.EVP_DecryptUpdate(ctx, out, byref(outl), ct, len(ct)) == 1
        total += outl.value
    tagbuf = ctypes.create_string_buffer(tag, 16)
    assert lib.EVP_CIPHER_CTX_ctrl(ctx, EVP_CTRL_GCM_SET_TAG, 16, tagbuf) == 1
    tail = ctypes.create_string_buffer(32)
    ok = lib.EVP_DecryptFinal_ex(ctx, tail, byref(outl)) == 1
    lib.EVP_CIPHER_CTX_free(ctx)
    if not ok:
        return None
    return out.raw[:total] + tail.raw[:outl.value]


# --------------------------------------------------------------------------
# SSH wire helpers
# --------------------------------------------------------------------------

def mpint(data):
    data = data.lstrip(b"\x00")
    if not data:
        return struct.pack(">I", 0)
    if data[0] & 0x80:
        data = b"\x00" + data
    return struct.pack(">I", len(data)) + data


def sshstr(data):
    if isinstance(data, str):
        data = data.encode()
    return struct.pack(">I", len(data)) + data


def u32(v):
    return struct.pack(">I", v)


class Reader:
    def __init__(self, data):
        self.d = data
        self.o = 0

    def u8(self):
        v = self.d[self.o]
        self.o += 1
        return v

    def u32(self):
        v = struct.unpack(">I", self.d[self.o:self.o + 4])[0]
        self.o += 4
        return v

    def u64(self):
        v = struct.unpack(">Q", self.d[self.o:self.o + 8])[0]
        self.o += 8
        return v

    def string(self):
        n = self.u32()
        v = self.d[self.o:self.o + n]
        self.o += n
        return v

    def rest(self):
        return self.d[self.o:]


SSH_MSG_DISCONNECT = 1
SSH_MSG_IGNORE = 2
SSH_MSG_SERVICE_REQUEST = 5
SSH_MSG_SERVICE_ACCEPT = 6
SSH_MSG_KEXINIT = 20
SSH_MSG_NEWKEYS = 21
SSH_MSG_KEX_ECDH_INIT = 30
SSH_MSG_KEX_ECDH_REPLY = 31
SSH_MSG_USERAUTH_REQUEST = 50
SSH_MSG_USERAUTH_FAILURE = 51
SSH_MSG_USERAUTH_SUCCESS = 52
SSH_MSG_USERAUTH_PK_OK = 60
SSH_MSG_USERAUTH_INFO_REQUEST = 60
SSH_MSG_USERAUTH_INFO_RESPONSE = 61
SSH_MSG_GLOBAL_REQUEST = 80
SSH_MSG_REQUEST_FAILURE = 82
SSH_MSG_CHANNEL_OPEN = 90
SSH_MSG_CHANNEL_OPEN_CONFIRMATION = 91
SSH_MSG_CHANNEL_WINDOW_ADJUST = 93
SSH_MSG_CHANNEL_DATA = 94
SSH_MSG_CHANNEL_EXTENDED_DATA = 95
SSH_MSG_CHANNEL_EOF = 96
SSH_MSG_CHANNEL_CLOSE = 97
SSH_MSG_CHANNEL_REQUEST = 98
SSH_MSG_CHANNEL_SUCCESS = 99
SSH_MSG_CHANNEL_FAILURE = 100


class Conn:
    def __init__(self, sock, host_seed, password, bad_sig, server_id=b"SSH-2.0-cssh-fake_1.0"):
        self.sock = sock
        self.host_seed = host_seed
        self.host_pub = ed25519_pub(host_seed)
        self.password = password
        self.bad_sig = bad_sig
        self.server_id = server_id
        self.client_id = b""
        self.out_key = None
        self.in_key = None
        self.out_iv = None
        self.in_iv = None
        self.out_counter = 0
        self.in_counter = 0
        self.session_id = None
        self.authed = False
        self.buf = b""

    def recv_exact(self, n):
        while len(self.buf) < n:
            chunk = self.sock.recv(65536)
            if not chunk:
                raise EOFError("client closed")
            self.buf += chunk
        out = self.buf[:n]
        self.buf = self.buf[n:]
        return out

    def send_packet(self, payload):
        if self.out_key is None:
            pad = 8 - ((5 + len(payload)) % 8)
            if pad < 4:
                pad += 8
            plen = 1 + len(payload) + pad
            self.sock.sendall(u32(plen) + bytes([pad]) + payload + os.urandom(pad))
            return
        pad = 16 - ((1 + len(payload)) % 16)
        if pad < 4:
            pad += 16
        plen = 1 + len(payload) + pad
        hdr = u32(plen)
        plain = bytes([pad]) + payload + os.urandom(pad)
        nonce = self.out_iv[:4] + struct.pack(">Q", self.out_counter)
        ct, tag = gcm_encrypt(self.out_key, nonce, hdr, plain)
        self.sock.sendall(hdr + ct + tag)
        self.out_counter = (self.out_counter + 1) & 0xFFFFFFFFFFFFFFFF

    def read_packet(self):
        if self.in_key is None:
            hdr = self.recv_exact(4)
            plen = struct.unpack(">I", hdr)[0]
            body = self.recv_exact(plen)
            pad = body[0]
            return body[1:plen - pad]
        hdr = self.recv_exact(4)
        plen = struct.unpack(">I", hdr)[0]
        if plen > 400000:
            raise ValueError("packet too large")
        body = self.recv_exact(plen + 16)
        nonce = self.in_iv[:4] + struct.pack(">Q", self.in_counter)
        plain = gcm_decrypt(self.in_key, nonce, hdr, body[:plen], body[plen:])
        if plain is None:
            raise ValueError("GCM authentication failed")
        self.in_counter = (self.in_counter + 1) & 0xFFFFFFFFFFFFFFFF
        pad = plain[0]
        return plain[1:plen - pad]

    def handshake(self):
        self.sock.sendall(self.server_id + b"\r\n")
        line = b""
        while not line.endswith(b"\n"):
            c = self.recv_exact(1)
            line += c
        self.client_id = line.rstrip(b"\r\n")
        client_kexinit = self.read_packet()
        assert client_kexinit[0] == SSH_MSG_KEXINIT
        cookie = os.urandom(16)
        server_kexinit = (
            bytes([SSH_MSG_KEXINIT]) + cookie
            + sshstr("curve25519-sha256")
            + sshstr("ssh-ed25519")
            + sshstr("aes256-gcm@openssh.com")
            + sshstr("aes256-gcm@openssh.com")
            + sshstr("hmac-sha2-256")
            + sshstr("hmac-sha2-256")
            + sshstr("none")
            + sshstr("none")
            + sshstr("")
            + sshstr("")
            + b"\x00" + u32(0)
        )
        self.send_packet(server_kexinit)
        init = self.read_packet()
        assert init[0] == SSH_MSG_KEX_ECDH_INIT
        r = Reader(init[1:])
        qc = r.string()
        priv, qs = x25519_generate()
        shared = x25519_shared(priv, qc)
        ks = sshstr("ssh-ed25519") + sshstr(self.host_pub)
        h_in = (
            sshstr(self.client_id) + sshstr(self.server_id)
            + sshstr(client_kexinit) + sshstr(server_kexinit)
            + sshstr(ks) + sshstr(qc) + sshstr(qs) + mpint(shared)
        )
        h = hashlib.sha256(h_in).digest()
        self.session_id = h
        sig = ed25519_sign(self.host_seed, h)
        if self.bad_sig:
            sig = bytes([sig[0] ^ 0xFF]) + sig[1:]
        sigblob = sshstr("ssh-ed25519") + sshstr(sig)
        self.send_packet(bytes([SSH_MSG_KEX_ECDH_REPLY]) + sshstr(ks) + sshstr(qs) + sshstr(sigblob))
        self.send_packet(bytes([SSH_MSG_NEWKEYS]))
        nk = self.read_packet()
        assert nk[0] == SSH_MSG_NEWKEYS
        kmp = mpint(shared)

        def kdf(letter):
            return hashlib.sha256(kmp + h + letter + self.session_id).digest()

        self.out_key = kdf(b"D")
        self.in_key = kdf(b"C")
        self.out_iv = kdf(b"B")
        self.in_iv = kdf(b"A")
        self.out_counter = struct.unpack(">Q", self.out_iv[4:12])[0]
        self.in_counter = struct.unpack(">Q", self.in_iv[4:12])[0]

    # ---------------- userauth ----------------

    def failure(self):
        self.send_packet(bytes([SSH_MSG_USERAUTH_FAILURE]) + sshstr("publickey,keyboard-interactive,password") + b"\x00")

    def handle_auth(self, payload):
        r = Reader(payload[1:])
        user = r.string().decode()
        service = r.string().decode()
        method = r.string().decode()
        if method == "publickey":
            has_sig = r.u8()
            algo = r.string().decode()
            blob = r.string()
            if not has_sig:
                self.send_packet(bytes([SSH_MSG_USERAUTH_PK_OK]) + sshstr(algo) + sshstr(blob))
                return False
            sigblob = r.string()
            sr = Reader(sigblob)
            salgo = sr.string().decode()
            sig = sr.string()
            kr = Reader(blob)
            kalgo = kr.string().decode()
            pub = kr.string()
            signed = (
                sshstr(self.session_id) + bytes([SSH_MSG_USERAUTH_REQUEST])
                + sshstr(user) + sshstr(service) + sshstr("publickey")
                + b"\x01" + sshstr(algo) + sshstr(blob)
            )
            if kalgo == "ssh-ed25519" and salgo == "ssh-ed25519" and ed25519_verify(pub, signed, sig):
                self.authed = True
                self.send_packet(bytes([SSH_MSG_USERAUTH_SUCCESS]))
                return True
            self.failure()
            return False
        if method == "keyboard-interactive":
            r.string()
            r.string()
            self.send_packet(
                bytes([SSH_MSG_USERAUTH_INFO_REQUEST]) + sshstr("") + sshstr("Fake server login") + sshstr("")
                + u32(1) + sshstr("Password: ") + b"\x00"
            )
            rep = self.read_packet()
            if rep[0] != SSH_MSG_USERAUTH_INFO_RESPONSE:
                self.failure()
                return False
            rr = Reader(rep[1:])
            n = rr.u32()
            answers = [rr.string().decode() for _ in range(n)]
            if self.password is not None and len(answers) == 1 and answers[0] == self.password:
                self.authed = True
                self.send_packet(bytes([SSH_MSG_USERAUTH_SUCCESS]))
                return True
            self.failure()
            return False
        if method == "password":
            r.u8()
            pw = r.string().decode()
            if self.password is not None and pw == self.password:
                self.authed = True
                self.send_packet(bytes([SSH_MSG_USERAUTH_SUCCESS]))
                return True
            self.failure()
            return False
        self.failure()
        return False

    # ---------------- channels ----------------

    def run(self):
        self.handshake()
        chan_remote = None
        while True:
            try:
                p = self.read_packet()
            except EOFError:
                return
            t = p[0]
            if t == SSH_MSG_DISCONNECT:
                return
            if t == SSH_MSG_IGNORE:
                continue
            if t == SSH_MSG_SERVICE_REQUEST:
                self.send_packet(bytes([SSH_MSG_SERVICE_ACCEPT]) + sshstr("ssh-userauth"))
                continue
            if t == SSH_MSG_USERAUTH_REQUEST:
                if self.handle_auth(p):
                    pass
                continue
            if t == SSH_MSG_GLOBAL_REQUEST:
                r = Reader(p[1:])
                r.string()
                want = r.u8()
                if want:
                    self.send_packet(bytes([SSH_MSG_REQUEST_FAILURE]))
                continue
            if t == SSH_MSG_CHANNEL_OPEN:
                r = Reader(p[1:])
                ctype = r.string().decode()
                cid = r.u32()
                r.u32()
                r.u32()
                chan_remote = cid
                self.send_packet(bytes([SSH_MSG_CHANNEL_OPEN_CONFIRMATION]) + u32(cid) + u32(0) + u32(2 * 1024 * 1024) + u32(32768))
                continue
            if t == SSH_MSG_CHANNEL_REQUEST:
                r = Reader(p[1:])
                r.u32()
                rtype = r.string().decode()
                want = r.u8()
                if rtype in ("pty-req", "env", "window-change"):
                    if want:
                        self.send_packet(bytes([SSH_MSG_CHANNEL_SUCCESS]) + u32(chan_remote))
                    continue
                if rtype in ("exec", "shell"):
                    if rtype == "exec":
                        cmd = r.string().decode()
                    else:
                        cmd = "shell"
                    if want:
                        self.send_packet(bytes([SSH_MSG_CHANNEL_SUCCESS]) + u32(chan_remote))
                    out = f"fake-{rtype}:{cmd}\n".encode()
                    self.send_packet(bytes([SSH_MSG_CHANNEL_DATA]) + u32(chan_remote) + sshstr(out))
                    if "stderr" in cmd:
                        self.send_packet(bytes([SSH_MSG_CHANNEL_EXTENDED_DATA]) + u32(chan_remote) + u32(1) + sshstr(b"fake-stderr\n"))
                    status = u32(0)
                    if "exit=" in cmd:
                        try:
                            status = u32(int(cmd.split("exit=")[1].split()[0]))
                        except ValueError:
                            status = u32(0)
                    self.send_packet(bytes([SSH_MSG_CHANNEL_REQUEST]) + u32(chan_remote) + sshstr("exit-status") + b"\x00" + status)
                    self.send_packet(bytes([SSH_MSG_CHANNEL_EOF]) + u32(chan_remote))
                    self.send_packet(bytes([SSH_MSG_CHANNEL_CLOSE]) + u32(chan_remote))
                    continue
                if want:
                    self.send_packet(bytes([SSH_MSG_CHANNEL_FAILURE]) + u32(chan_remote))
                continue
            if t == SSH_MSG_CHANNEL_CLOSE:
                return
            if t == SSH_MSG_CHANNEL_DATA:
                r = Reader(p[1:])
                r.u32()
                data = r.string()
                if chan_remote is not None and data:
                    self.send_packet(bytes([SSH_MSG_CHANNEL_DATA]) + u32(chan_remote) + sshstr(data))
                continue
            if t == SSH_MSG_CHANNEL_EOF:
                continue
            # ignore anything else


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=0)
    ap.add_argument("--password", default=None)
    ap.add_argument("--bad-sig", action="store_true")
    ap.add_argument("--seed", default="01" * 32)
    ap.add_argument("--one-shot", action="store_true")
    ap.add_argument("--max-connections", type=int, default=50)
    args = ap.parse_args()
    seed = bytes.fromhex(args.seed)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", args.port))
    srv.listen(16)
    print(f"PORT {srv.getsockname()[1]}", flush=True)
    served = 0
    while served < args.max_connections:
        conn, _ = srv.accept()
        served += 1
        try:
            c = Conn(conn, seed, args.password, args.bad_sig)
            c.run()
        except Exception as exc:  # keep serving other connections
            print(f"session error: {exc!r}", file=sys.stderr, flush=True)
        finally:
            try:
                conn.close()
            except OSError:
                pass
        if args.one_shot:
            break
    srv.close()


if __name__ == "__main__":
    main()
