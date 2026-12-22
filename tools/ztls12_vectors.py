#!/usr/bin/env python3
"""Reference TLS 1.2 server flights for the ztls12 client tests.

Two complete handshakes with fixed entropy, both ECDHE over x25519 with
AES-128-GCM and SHA-256, Extended Master Secret (RFC 7627) and the TLS 1.2 PRF:
  flight A: TLS_ECDHE_ECDSA_WITH_AES_128_GCM_SHA256 (0xC02B), P-256 leaf,
            ServerKeyExchange signed with ecdsa_secp256r1_sha256 (0x0403)
  flight B: TLS_ECDHE_RSA_WITH_AES_128_GCM_SHA256 (0xC02F), RSA leaf,
            ServerKeyExchange signed with rsa_pkcs1_sha256 (0x0401)
Primitives come from python `cryptography`, independent of the C code.
Writes userspace/desktop/tests/test_ztls12_vec.h.
Usage: <venv>/bin/python tools/ztls12_vectors.py
"""
import datetime, hashlib, hmac, os, struct
from cryptography import x509
from cryptography.x509.oid import NameOID, ExtendedKeyUsageOID
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa, padding, x25519, ec
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

HOST = b"ztls.test"
NOW = 1797724800

def sha(b): return hashlib.sha256(b).digest()
def prf(secret, label, seed, n):
    """TLS 1.2 PRF = P_SHA256 (RFC 5246 section 5)."""
    s = label + seed
    out, a = b"", s
    while len(out) < n:
        a = hmac.new(secret, a, hashlib.sha256).digest()
        out += hmac.new(secret, a + s, hashlib.sha256).digest()
    return out[:n]
def hs(t, body): return bytes([t]) + len(body).to_bytes(3, "big") + body
def rec(ct, body): return bytes([ct, 3, 3]) + struct.pack(">H", len(body)) + body
def seal(key, iv4, seq, ct, plain):
    explicit = seq.to_bytes(8, "big")
    aad = explicit + bytes([ct, 3, 3]) + struct.pack(">H", len(plain))
    body = explicit + AESGCM(key).encrypt(iv4 + explicit, plain, aad)
    return rec(ct, body)

def build_ch(cr, x_pub):
    sni_list = bytes([0]) + struct.pack(">H", len(HOST)) + HOST
    sni = struct.pack(">H", len(sni_list)) + sni_list
    exts = struct.pack(">HH", 0, len(sni)) + sni
    exts += bytes.fromhex("000a00040002001d")           # supported_groups: x25519
    exts += bytes.fromhex("000b00020100")               # ec_point_formats: uncompressed
    exts += bytes.fromhex("000d00080006" + "040308040401")  # signature_algorithms: ecdsa, pss, pkcs1
    exts += bytes.fromhex("00170000")                   # extended_master_secret
    suites = bytes.fromhex("c02b" + "c02f" + "00ff")    # ECDSA, RSA, SCSV
    body = bytes([3, 3]) + cr + bytes([0]) + struct.pack(">H", len(suites)) + suites + bytes([1, 0])
    body += struct.pack(">H", len(exts)) + exts
    return hs(1, body)

def flight(suite, leaf, leaf_key, cr, sr, sx_priv, cx_pub, ch):
    """Returns the server records and the expected client output for one suite."""
    sx_pub = sx_priv.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    shared = sx_priv.exchange(x25519.X25519PublicKey.from_public_bytes(cx_pub))
    leaf_der = leaf.public_bytes(serialization.Encoding.DER)
    sh = hs(2, bytes([3, 3]) + sr + bytes([0]) + suite + bytes([0]) + bytes.fromhex("0004" + "0017" + "0000"))
    cert = hs(11, (len(leaf_der) + 3).to_bytes(3, "big") + len(leaf_der).to_bytes(3, "big") + leaf_der)
    params = bytes([3]) + bytes.fromhex("001d") + bytes([32]) + sx_pub
    signed = cr + sr + params
    if isinstance(leaf_key, ec.EllipticCurvePrivateKey):
        sig = leaf_key.sign(signed, ec.ECDSA(hashes.SHA256()))
        alg = bytes.fromhex("0403")
    else:
        sig = leaf_key.sign(signed, padding.PKCS1v15(), hashes.SHA256())
        alg = bytes.fromhex("0401")
    ske = hs(12, params + alg + struct.pack(">H", len(sig)) + sig)
    shd = hs(14, b"")
    # client key exchange: client x25519 public key
    cke = hs(16, bytes([32]) + cx_pub)
    flight_recs = rec(22, sh) + rec(22, cert) + rec(22, ske) + rec(22, shd)
    th_cke = sha(ch + sh + cert + ske + shd + cke)
    pre = shared
    master = prf(pre, b"extended master secret", th_cke, 48)
    kb = prf(master, b"key expansion", sr + cr, 40)
    c_key, s_key, c_iv, s_iv = kb[0:16], kb[16:32], kb[32:36], kb[36:40]
    c_fin = prf(master, b"client finished", th_cke, 12)
    cfin_msg = hs(20, c_fin)
    client_out = rec(22, cke) + rec(20, b"\x01") + seal(c_key, c_iv, 0, 22, cfin_msg)
    th_cfin = sha(ch + sh + cert + ske + shd + cke + cfin_msg)
    s_fin = prf(master, b"server finished", th_cfin, 12)
    sfin_msg = hs(20, s_fin)
    server_fin_rec = rec(20, b"\x01") + seal(s_key, s_iv, 0, 22, sfin_msg)
    # application data: client writes continue at seq 1, server at seq 1
    srv_app = seal(s_key, s_iv, 1, 23, b"hello from server")
    cli_app = seal(c_key, c_iv, 1, 23, b"GET / HTTP/1.1\r\n")
    return dict(flight=flight_recs, client_out=client_out, server_fin=server_fin_rec,
                srv_app=srv_app, cli_app=cli_app, cke=rec(22, cke))

def main():
    cr = sha(b"ztls12 client random")
    cx_bytes = sha(b"ztls12 client x25519")
    sr = sha(b"ztls12 server random")
    sx_bytes = sha(b"ztls12 server x25519")
    cx_priv = x25519.X25519PrivateKey.from_private_bytes(cx_bytes)
    cx_pub = cx_priv.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    sx_priv = x25519.X25519PrivateKey.from_private_bytes(sx_bytes)

    root_key = rsa.generate_private_key(65537, 2048)
    rsa_leaf_key = rsa.generate_private_key(65537, 2048)
    ec_leaf_key = ec.generate_private_key(ec.SECP256R1())
    nb = datetime.datetime(2026, 1, 1, tzinfo=datetime.timezone.utc)
    na = datetime.datetime(2029, 1, 1, tzinfo=datetime.timezone.utc)
    root_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "ZeroOS Test Root")])
    root = (x509.CertificateBuilder().subject_name(root_name).issuer_name(root_name)
            .public_key(root_key.public_key()).serial_number(1).not_valid_before(nb).not_valid_after(na)
            .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
            .sign(root_key, hashes.SHA256()))
    def leaf_for(pub, serial):
        return (x509.CertificateBuilder()
                .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "ztls.test")]))
                .issuer_name(root_name).public_key(pub).serial_number(serial)
                .not_valid_before(nb).not_valid_after(na)
                .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
                .add_extension(x509.SubjectAlternativeName([x509.DNSName("ztls.test")]), critical=False)
                .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
                .sign(root_key, hashes.SHA256()))
    ec_leaf = leaf_for(ec_leaf_key.public_key(), 4)
    rsa_leaf = leaf_for(rsa_leaf_key.public_key(), 5)

    ch = build_ch(cr, cx_pub)
    A = flight(bytes.fromhex("c02b"), ec_leaf, ec_leaf_key, cr, sr, sx_priv, cx_pub, ch)
    B = flight(bytes.fromhex("c02f"), rsa_leaf, rsa_leaf_key, cr, sr, sx_priv, cx_pub, ch)
    # Make sure the EC suite flight really uses a different leaf: the RSA suite
    # flight with the EC suite byte patched is the key-type mismatch negative.
    B_sh_offset = 5 + 4 + 2 + 32 + 1  # record hdr + hs hdr + version + random + sid len
    b_mismatch = bytearray(B["flight"])
    b_mismatch[B_sh_offset] = 0xc0
    b_mismatch[B_sh_offset + 1] = 0x2b
    # tampered ServerKeyExchange signature (flip the last byte of the signature)
    def flip_last_ske(flight_bytes):
        # the SKE is the third record in the flight
        recs = []
        i = 0
        while i < len(flight_bytes):
            L = struct.unpack(">H", flight_bytes[i + 3:i + 5])[0]
            recs.append((i, 5 + L))
            i += 5 + L
        s, l = recs[2]
        b = bytearray(flight_bytes)
        b[s + l - 1] ^= 1
        return bytes(b)
    A_badske = flip_last_ske(A["flight"])
    # tampered encrypted server Finished
    sfin = bytearray(A["server_fin"])
    sfin[-3] ^= 1
    A_badfin = bytes(sfin)

    def carr(name, data):
        lines = []
        for i in range(0, len(data), 16):
            lines.append("    " + ", ".join("0x%02x" % b for b in data[i:i + 16]) + ",")
        return "static const uint8_t %s[%d] = {\n%s\n};\n" % (name, len(data), "\n".join(lines))

    out = ["/* Generated by tools/ztls12_vectors.py. Do not edit by hand. */\n"]
    out.append("#define ZT12_NOW %dU\n" % NOW)
    out.append(carr("ZT12_ENTROPY", cr + cx_bytes))
    out.append(carr("ZT12_CLIENT_HELLO", ch))
    out.append(carr("ZT12_A_FLIGHT", A["flight"]))
    out.append(carr("ZT12_A_CLIENT_OUT", A["client_out"]))
    out.append(carr("ZT12_A_SERVER_FIN", A["server_fin"]))
    out.append(carr("ZT12_A_SRV_APP", A["srv_app"]))
    out.append(carr("ZT12_A_CLI_APP", A["cli_app"]))
    out.append(carr("ZT12_A_BADSKE", A_badske))
    out.append(carr("ZT12_A_BADFIN", A_badfin))
    out.append(carr("ZT12_B_FLIGHT", B["flight"]))
    out.append(carr("ZT12_B_CLIENT_OUT", B["client_out"]))
    out.append(carr("ZT12_B_SERVER_FIN", B["server_fin"]))
    out.append(carr("ZT12_B_MISMATCH", bytes(b_mismatch)))
    out.append(carr("ZT12_ROOT_DER", root.public_bytes(serialization.Encoding.DER)))
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "userspace", "desktop", "tests", "test_ztls12_vec.h")
    with open(path, "w") as f:
        f.write("".join(out))
    print("wrote", os.path.normpath(path), "ch", len(ch), "A", len(A["flight"]), "B", len(B["flight"]))

if __name__ == "__main__":
    main()
