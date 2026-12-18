#!/usr/bin/env python3
"""Differential deterministic Ed25519 signing/verification against OpenSSL.

Hosted development evidence; does not establish constant-time behavior, full
input coverage, independent review, or production key management.
"""
import ctypes
import hashlib
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
VENDOR = ROOT / "kernel/ed25519_vendor"
SOURCES = [ROOT / "kernel/ed25519.c"] + [
    VENDOR / f"{name}.c"
    for name in ("fe", "ge", "sc", "sha512", "verify", "sign", "keypair")
]
PKEY_PREFIX = bytes.fromhex("302e020100300506032b657004220420")
PUB_PREFIX = bytes.fromhex("302a300506032b6570032100")


def run(*args):
    return subprocess.run(args, check=True, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE).stdout


def buf(data):
    return (ctypes.c_ubyte * len(data)).from_buffer_copy(data)


def main():
    with tempfile.TemporaryDirectory(prefix="zeroos-ed25519-") as directory:
        tmp = Path(directory)
        library = tmp / "ed25519.so"
        run("gcc", "-shared", "-fPIC", "-O2", f"-I{ROOT / 'kernel'}",
            f"-I{VENDOR}", *(str(p) for p in SOURCES), "-o", str(library))
        lib = ctypes.CDLL(str(library))
        byteptr = ctypes.POINTER(ctypes.c_ubyte)
        lib.ed25519_create_keypair.argtypes = [byteptr, byteptr, byteptr]
        lib.ed25519_sign.argtypes = [byteptr, byteptr, ctypes.c_size_t,
                                     byteptr, byteptr]
        lib.zeroos_ed25519_verify.argtypes = [byteptr, byteptr, ctypes.c_uint32,
                                              byteptr]
        lib.zeroos_ed25519_verify.restype = ctypes.c_int
        for i in range(24):
            seed = hashlib.sha256(b"zeroos deterministic interop seed" + bytes([i])).digest()
            message = hashlib.shake_256(b"interop message" + bytes([i])).digest(1 + i * 13)
            keyfile, msgfile, sigfile = tmp / "key.der", tmp / "message", tmp / "sig"
            keyfile.write_bytes(PKEY_PREFIX + seed)
            msgfile.write_bytes(message)
            openssl_pub = run("openssl", "pkey", "-inform", "DER", "-in",
                              str(keyfile), "-pubout", "-outform", "DER")
            if not openssl_pub.startswith(PUB_PREFIX) or len(openssl_pub) != len(PUB_PREFIX) + 32:
                raise AssertionError("unexpected OpenSSL public key encoding")
            run("openssl", "pkeyutl", "-sign", "-rawin", "-inkey", str(keyfile),
                "-keyform", "DER", "-in", str(msgfile), "-out", str(sigfile))
            openssl_sig = sigfile.read_bytes()
            public, private, signature = (ctypes.c_ubyte * 32)(), (ctypes.c_ubyte * 64)(), (ctypes.c_ubyte * 64)()
            payload = buf(message)
            lib.ed25519_create_keypair(public, private, buf(seed))
            lib.ed25519_sign(signature, payload, len(message), public, private)
            if bytes(public) != openssl_pub[len(PUB_PREFIX):] or bytes(signature) != openssl_sig:
                raise AssertionError(f"OpenSSL signature/key mismatch at case {i}")
            if lib.zeroos_ed25519_verify(buf(openssl_sig), payload, len(message), public) != 0:
                raise AssertionError(f"OpenSSL signature rejected at case {i}")
            bad_sig = bytearray(openssl_sig)
            bad_sig[i % len(bad_sig)] ^= 1
            if lib.zeroos_ed25519_verify(buf(bad_sig), payload, len(message), public) == 0:
                raise AssertionError(f"tampered signature accepted at case {i}")
    print("Ed25519/OpenSSL differential interop: PASS (24 cases)")


if __name__ == "__main__":
    main()
