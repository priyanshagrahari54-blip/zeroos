#!/usr/bin/env python3
"""Reference TLS 1.3 server flight for the ztls13 client tests.

Generates userspace/desktop/tests/test_ztls13_vec.h: a full handshake with
fixed client/server entropy, one TLS_AES_128_GCM_SHA256 suite, X25519 key
share, and an RSA-PSS (rsa_pss_rsae_sha256) CertificateVerify.  The primitives
come from the python `cryptography` package, independent of the C code.

Usage: <venv>/bin/python tools/ztls13_vectors.py
"""
import datetime, hashlib, hmac, struct, os
from cryptography import x509
from cryptography.x509.oid import NameOID, ExtendedKeyUsageOID
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import rsa, padding, x25519, ec
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

HOST = b"ztls.test"
OTHER_HOST = b"other.test"  # SNI for a flight whose leaf does not match
NOW = 1797724800  # 2026-12-20T00:00:00Z, same as the desktop tests

def sha(b): return hashlib.sha256(b).digest()
def hkdf_extract(salt, ikm): return hmac.new(salt if salt else bytes(32), ikm, hashlib.sha256).digest()
def hkdf_expand(prk, info, L):
    t, okm, i = b"", b"", 1
    while len(okm) < L:
        t = hmac.new(prk, t + info + bytes([i]), hashlib.sha256).digest()
        okm += t; i += 1
    return okm[:L]
def expand_label(secret, label, ctx, L):
    full = b"tls13 " + label
    info = struct.pack(">HB", L, len(full)) + full + bytes([len(ctx)]) + ctx
    return hkdf_expand(secret, info, L)
def derive(secret, label, th): return expand_label(secret, label, th, 32)
def hs(t, body): return bytes([t]) + len(body).to_bytes(3, "big") + body
def rec(ct, body): return bytes([ct, 3, 3]) + struct.pack(">H", len(body)) + body
def nonce_for(iv, seq): return bytes(a ^ b for a, b in zip(iv, seq.to_bytes(12, "big")))
def seal(key, iv, seq, inner_type, plain):
    inner = plain + bytes([inner_type])
    aad = bytes([0x17, 3, 3]) + struct.pack(">H", len(inner) + 16)
    return rec(0x17, AESGCM(key).encrypt(nonce_for(iv, seq), inner, aad))

QTP_CLIENT = bytes.fromhex("04048010 0000".replace(" ",""))  # initial_max_data = 1 MiB (varint, RFC 9000 16)
QTP_SERVER = bytes.fromhex("04048020 0000".replace(" ",""))  # initial_max_data = 2 MiB (varint, RFC 9000 16)

def build_client_hello(random, x_pub, host, qtp=None):
    sni_list = bytes([0]) + struct.pack(">H", len(host)) + host   # one host_name entry
    sni_data = struct.pack(">H", len(sni_list)) + sni_list
    exts = b""
    exts += struct.pack(">HH", 0, len(sni_data)) + sni_data
    exts += bytes.fromhex("000a00040002001d")
    exts += bytes.fromhex("000d00060004" + "08040403")
    exts += bytes.fromhex("002b000302" + "0304")
    exts += struct.pack(">HHHH", 0x33, 38, 36, 0x1d) + struct.pack(">H", 32) + x_pub
    if qtp is not None:
        exts += struct.pack(">HH", 0x39, len(qtp)) + qtp  # quic_transport_parameters
    body = bytes([3, 3]) + random + bytes([0]) + bytes.fromhex("00021301") + bytes([1, 0])
    body += struct.pack(">H", len(exts)) + exts
    return hs(1, body)

def flight(host, client_random, cx_pub, sx_pub, shared, server_random, leaf, leaf_key, root_der_unused=None, qtp_client=None, qtp_server=None):
    """Builds every server record for one ClientHello (SNI = host)."""
    ch = build_client_hello(client_random, cx_pub, host, qtp_client)
    leaf_der = leaf.public_bytes(serialization.Encoding.DER)
    # ServerHello
    sh_body = bytes([3, 3]) + server_random + bytes([0]) + bytes.fromhex("1301") + bytes([0])
    sh_exts = bytes.fromhex("002b0002" + "0304") + struct.pack(">HHH", 0x33, 36, 0x1d) + struct.pack(">H", 32) + sx_pub
    sh_body += struct.pack(">H", len(sh_exts)) + sh_exts
    sh = hs(2, sh_body)
    sh_rec = rec(0x16, sh)
    ccs_rec = bytes.fromhex("140303000101")

    th = sha(ch + sh)
    zeros = bytes(32)
    early = hkdf_extract(None, zeros)
    derived = derive(early, b"derived", sha(b""))
    hs_secret = hkdf_extract(derived, shared)
    c_hs = derive(hs_secret, b"c hs traffic", th)
    s_hs = derive(hs_secret, b"s hs traffic", th)
    s_key, s_iv = expand_label(s_hs, b"key", b"", 16), expand_label(s_hs, b"iv", b"", 12)
    c_key, c_iv = expand_label(c_hs, b"key", b"", 16), expand_label(c_hs, b"iv", b"", 12)

    # EncryptedExtensions (empty), Certificate (leaf only)
    if qtp_server is None:
        ee = hs(8, b"\x00\x00")
    else:
        ext = struct.pack(">HH", 0x39, len(qtp_server)) + qtp_server
        ee = hs(8, struct.pack(">H", len(ext)) + ext)
    cert_entry = len(leaf_der).to_bytes(3, "big") + leaf_der + b"\x00\x00"
    cert_msg = hs(11, b"\x00" + len(cert_entry).to_bytes(3, "big") + cert_entry)
    rec1 = seal(s_key, s_iv, 0, 22, ee + cert_msg)
    th_cert = sha(ch + sh + ee + cert_msg)
    context = b" " * 64 + b"TLS 1.3, server CertificateVerify" + b"\x00" + th_cert
    if isinstance(leaf_key, ec.EllipticCurvePrivateKey):
        sig = leaf_key.sign(context, ec.ECDSA(hashes.SHA256()))  # DER ECDSA-Sig-Value
        alg = "0403"
    else:
        sig = leaf_key.sign(context, padding.PSS(mgf=padding.MGF1(hashes.SHA256()), salt_length=32), hashes.SHA256())
        alg = "0804"
    cv = hs(15, bytes.fromhex(alg) + struct.pack(">H", len(sig)) + sig)
    th_cv = sha(ch + sh + ee + cert_msg + cv)
    s_fin_key = expand_label(s_hs, b"finished", b"", 32)
    s_fin = hs(20, hmac.new(s_fin_key, th_cv, hashlib.sha256).digest())
    rec2 = seal(s_key, s_iv, 1, 22, cv + s_fin)
    th_sf = sha(ch + sh + ee + cert_msg + cv + s_fin)
    # Negative flights, sealed with the real server keys.  Each is wrong in
    # one place only, so the client must fail at exactly that check.
    bad_sig = bytearray(sig); bad_sig[-1] ^= 1
    cv_bad = hs(15, bytes.fromhex(alg) + struct.pack(">H", len(bad_sig)) + bytes(bad_sig))
    rec2_badsig = seal(s_key, s_iv, 1, 22, cv_bad + s_fin)
    rec2_badfin = seal(s_key, s_iv, 1, 22, cv + hs(20, bytes(32)))

    derived2 = derive(hs_secret, b"derived", sha(b""))
    master = hkdf_extract(derived2, zeros)
    c_ap, s_ap = derive(master, b"c ap traffic", th_sf), derive(master, b"s ap traffic", th_sf)
    cap_key, cap_iv = expand_label(c_ap, b"key", b"", 16), expand_label(c_ap, b"iv", b"", 12)
    sap_key, sap_iv = expand_label(s_ap, b"key", b"", 16), expand_label(s_ap, b"iv", b"", 12)

    c_fin_key = expand_label(c_hs, b"finished", b"", 32)
    client_fin = hs(20, hmac.new(c_fin_key, th_sf, hashlib.sha256).digest())
    client_fin_rec = seal(c_key, c_iv, 0, 22, client_fin)

    server_app_plain = b"hello from server"
    server_app_rec = seal(sap_key, sap_iv, 0, 23, server_app_plain)
    client_app_plain = b"GET / HTTP/1.1\r\n"
    client_app_rec = seal(cap_key, cap_iv, 0, 23, client_app_plain)

    return dict(ch=ch, sh_rec=sh_rec, ccs_rec=ccs_rec, rec1=rec1, rec2=rec2, client_fin_rec=client_fin_rec,
                pt_ee_cert=ee + cert_msg, pt_cv=cv, pt_sfin=s_fin, pt_cfin=client_fin, pt_sh=sh,
                server_app_rec=server_app_rec, client_app_rec=client_app_rec, rec2_badsig=rec2_badsig,
                rec2_badfin=rec2_badfin, server_app_plain=server_app_plain, client_app_plain=client_app_plain)

def main():
    client_random = sha(b"ztls13 client random")
    client_x = sha(b"ztls13 client x25519")
    server_random = sha(b"ztls13 server random")
    server_x = sha(b"ztls13 server x25519")
    cx_priv = x25519.X25519PrivateKey.from_private_bytes(client_x)
    cx_pub = cx_priv.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    sx_priv = x25519.X25519PrivateKey.from_private_bytes(server_x)
    sx_pub = sx_priv.public_key().public_bytes(serialization.Encoding.Raw, serialization.PublicFormat.Raw)
    shared = sx_priv.exchange(x25519.X25519PublicKey.from_public_bytes(cx_pub))

    # --- certificates: self-signed root (pathlen 0) and a serverAuth leaf ---
    root_key = rsa.generate_private_key(65537, 2048)
    leaf_key = rsa.generate_private_key(65537, 2048)
    nb = datetime.datetime(2026, 1, 1, tzinfo=datetime.timezone.utc)
    na = datetime.datetime(2029, 1, 1, tzinfo=datetime.timezone.utc)
    root_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "ZeroOS Test Root")])
    root = (x509.CertificateBuilder().subject_name(root_name).issuer_name(root_name)
            .public_key(root_key.public_key()).serial_number(1).not_valid_before(nb).not_valid_after(na)
            .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
            .sign(root_key, hashes.SHA256()))
    leaf = (x509.CertificateBuilder()
            .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "ztls.test")]))
            .issuer_name(root_name).public_key(leaf_key.public_key()).serial_number(2)
            .not_valid_before(nb).not_valid_after(na)
            .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
            .add_extension(x509.SubjectAlternativeName([x509.DNSName("ztls.test")]), critical=False)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
            .sign(root_key, hashes.SHA256()))
    root_der = root.public_bytes(serialization.Encoding.DER)
    leaf_der = leaf.public_bytes(serialization.Encoding.DER)

    # EC leaf (P-256) signed by the RSA root: exercises the ECDSA certificate
    # path in zx509 and the 0x0403 CertificateVerify in the client.
    ec_key = ec.generate_private_key(ec.SECP256R1())
    ec_leaf = (x509.CertificateBuilder()
               .subject_name(x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, "ztls.test")]))
               .issuer_name(root_name).public_key(ec_key.public_key()).serial_number(3)
               .not_valid_before(nb).not_valid_after(na)
               .add_extension(x509.BasicConstraints(ca=False, path_length=None), critical=True)
               .add_extension(x509.SubjectAlternativeName([x509.DNSName("ztls.test")]), critical=False)
               .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), critical=False)
               .sign(root_key, hashes.SHA256()))
    ec_flight = flight(HOST, client_random, cx_pub, sx_pub, shared, server_random, ec_leaf, ec_key)
    f = flight(HOST, client_random, cx_pub, sx_pub, shared, server_random, leaf, leaf_key)
    q = flight(HOST, client_random, cx_pub, sx_pub, shared, server_random, leaf, leaf_key, qtp_client=QTP_CLIENT, qtp_server=QTP_SERVER)
    other = flight(OTHER_HOST, client_random, cx_pub, sx_pub, shared, server_random, leaf, leaf_key)
    ch, sh_rec, ccs_rec = f["ch"], f["sh_rec"], f["ccs_rec"]
    rec1, rec2, client_fin_rec = f["rec1"], f["rec2"], f["client_fin_rec"]
    server_app_rec, client_app_rec = f["server_app_rec"], f["client_app_rec"]
    server_app_plain, client_app_plain = f["server_app_plain"], f["client_app_plain"]
    rec2_badsig, rec2_badfin = f["rec2_badsig"], f["rec2_badfin"]

    def carr(name, data):
        lines = []
        for i in range(0, len(data), 16):
            lines.append("    " + ", ".join("0x%02x" % b for b in data[i:i + 16]) + ",")
        return "static const uint8_t %s[%d] = {\n%s\n};\n" % (name, len(data), "\n".join(lines))

    out = []
    out.append("/* Generated by tools/ztls13_vectors.py. Do not edit by hand. */\n")
    out.append("#define ZT13_NOW %dU\n" % NOW)
    out.append("#define ZT13_HOST \"ztls.test\"\n")
    out.append("#define ZT13_HOST_LEN 9\n")
    out.append(carr("ZT13_ENTROPY", client_random + client_x))
    out.append(carr("ZT13_CLIENT_HELLO", ch))
    out.append(carr("ZT13_SH_REC", sh_rec))
    out.append(carr("ZT13_CCS_REC", ccs_rec))
    out.append(carr("ZT13_REC1", rec1))
    out.append(carr("ZT13_REC2", rec2))
    out.append(carr("ZT13_CLIENT_FIN_REC", client_fin_rec))
    out.append(carr("ZT13_REC2_BADSIG", rec2_badsig))
    out.append(carr("ZT13_REC2_BADFIN", rec2_badfin))
    out.append(carr("ZT13_SERVER_APP_REC", server_app_rec))
    out.append(carr("ZT13_CLIENT_APP_REC", client_app_rec))
    out.append("#define ZT13_SERVER_APP_PT \"hello from server\"\n")
    out.append("#define ZT13_SERVER_APP_LEN 17\n")
    out.append("#define ZT13_CLIENT_APP_PT \"GET / HTTP/1.1\\r\\n\"\n")
    out.append("#define ZT13_CLIENT_APP_LEN 16\n")
    out.append(carr("ZT13_QTP_CLIENT", QTP_CLIENT))
    out.append(carr("ZT13_QTP_SERVER", QTP_SERVER))
    out.append(carr("ZT13_QUIC_CH", q["ch"]))
    out.append(carr("ZT13_QUIC_PT_SH", q["pt_sh"]))
    out.append(carr("ZT13_QUIC_PT_EE_CERT", q["pt_ee_cert"]))
    out.append(carr("ZT13_QUIC_PT_CV", q["pt_cv"]))
    out.append(carr("ZT13_QUIC_PT_SFIN", q["pt_sfin"]))
    out.append(carr("ZT13_QUIC_PT_CFIN", q["pt_cfin"]))
    out.append(carr("ZT13_PT_SH", f["pt_sh"]))
    out.append(carr("ZT13_PT_EE_CERT", f["pt_ee_cert"]))
    out.append(carr("ZT13_PT_CV", f["pt_cv"]))
    out.append(carr("ZT13_PT_SFIN", f["pt_sfin"]))
    out.append(carr("ZT13_PT_CFIN", f["pt_cfin"]))
    out.append(carr("ZT13_OTHER_CH", other["ch"]))
    out.append(carr("ZT13_OTHER_REC1", other["rec1"]))
    out.append(carr("ZT13_OTHER_REC2", other["rec2"]))
    out.append(carr("ZT13_EC_LEAF_DER", ec_leaf.public_bytes(serialization.Encoding.DER)))
    out.append(carr("ZT13_EC_REC1", ec_flight["rec1"]))
    out.append(carr("ZT13_EC_REC2", ec_flight["rec2"]))
    out.append(carr("ZT13_ROOT_DER", root_der))
    out.append(carr("ZT13_LEAF_DER", leaf_der))
    out.append("#define ZT13_ROOT_LEN %d\n" % len(root_der))
    out.append("#define ZT13_LEAF_LEN %d\n" % len(leaf_der))
    path = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "userspace", "desktop", "tests", "test_ztls13_vec.h")
    with open(path, "w") as f:
        f.write("".join(out))
    print("wrote", os.path.normpath(path), "client_hello", len(ch), "rec1", len(rec1), "rec2", len(rec2))

if __name__ == "__main__":
    main()
