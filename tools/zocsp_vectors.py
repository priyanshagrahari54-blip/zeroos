#!/usr/bin/env python3
"""Reference vectors for userspace/desktop/src/zocsp.c (RFC 6960).

Signs basic OCSP responses with python `cryptography`: one ECDSA P-256 CA and
one RSA-2048 CA, each answering for a good, a revoked, and an unknown serial.
Also an unauthorized (responseStatus 6) response.  Issuer key hash is SHA-256
of the subjectPublicKey BIT STRING contents, as CertID requires.
Writes userspace/desktop/tests/test_zocsp_vec.h.  Fixed NOW for stable output.
"""
import datetime, hashlib, os
from cryptography import x509
from cryptography.x509.oid import NameOID
from cryptography.x509 import ocsp
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec, rsa, padding

HERE = os.path.dirname(os.path.abspath(__file__))
OUT = os.path.join(HERE, "..", "userspace", "desktop", "tests", "test_zocsp_vec.h")
NOW = 1797724800
GOOD, REVOKED, UNKNOWN = 0x1001, 0x1002, 0x1003
RSA_GOOD = 0x2001

def utc(ts):
    return datetime.datetime.fromtimestamp(ts, datetime.timezone.utc)

def tlv(tag, body):
    n = len(body)
    if n < 0x80:
        hdr = bytes([n])
    else:
        nb = (n.bit_length() + 7) // 8
        hdr = bytes([0x80 | nb]) + n.to_bytes(nb, "big")
    return bytes([tag]) + hdr + body

def seq(*parts): return tlv(0x30, b"".join(parts))
def octets(b): return tlv(0x04, b)
def integer(v):
    b = v.to_bytes((v.bit_length() + 8) // 8, "big")
    return tlv(0x02, b)
def gentime(ts): return tlv(0x18, utc(ts).strftime("%Y%m%d%H%M%SZ").encode())
def oid(raw): return tlv(0x06, raw)
def null(): return b"\x05\x00"

OID_SHA256 = bytes.fromhex("608648016503040201")
OID_BASIC = bytes.fromhex("2b0601050507300101")
OID_ECDSA_SHA256 = bytes.fromhex("2a8648ce3d040302")
OID_RSA_SHA256 = bytes.fromhex("2a864886f70d01010b")

def make_ca(key, cn):
    name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, cn)])
    now = datetime.datetime(2026, 1, 1, tzinfo=datetime.timezone.utc)
    return (x509.CertificateBuilder().subject_name(name).issuer_name(name)
            .public_key(key.public_key()).serial_number(1).not_valid_before(now)
            .not_valid_after(datetime.datetime(2029, 1, 1, tzinfo=datetime.timezone.utc))
            .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
            .sign(key, hashes.SHA256()))

def key_hash(pub):
    """SHA-256 of the subjectPublicKey BIT STRING contents (RFC 6960 4.1.1)."""
    if isinstance(pub, rsa.RSAPublicKey):
        contents = pub.public_bytes(serialization.Encoding.DER, serialization.PublicFormat.PKCS1)
    else:
        contents = pub.public_bytes(serialization.Encoding.X962, serialization.PublicFormat.UncompressedPoint)
    return hashlib.sha256(contents).digest()

def single(issuer_name_hash, issuer_key_hash, serial, status):
    cert_id = seq(seq(oid(OID_SHA256), null()), octets(issuer_name_hash), octets(issuer_key_hash),
                  integer(serial))
    if status == "good":
        st = bytes([0x80, 0x00])
    elif status == "revoked":
        st = tlv(0xa1, gentime(NOW - 2 * 86400))
    else:
        st = bytes([0x82, 0x00])
    return seq(cert_id, st, gentime(NOW - 3600), tlv(0xa0, gentime(NOW + 86400)))

def basic_response(key, sig_oid, singles_der, key_id):
    # responderID byKey [2] EXPLICIT OCTET STRING (SHA-1 of the key bits)
    responder = tlv(0xa2, octets(key_id))
    tbs = seq(responder, gentime(NOW), seq(*singles_der))
    if isinstance(key, ec.EllipticCurvePrivateKey):
        sig = key.sign(tbs, ec.ECDSA(hashes.SHA256()))
    else:
        sig = key.sign(tbs, padding.PKCS1v15(), hashes.SHA256())
    # ecdsa-with-SHA256 has absent parameters; sha256WithRSAEncryption has NULL
    params = b"" if sig_oid == OID_ECDSA_SHA256 else null()
    basic = seq(tbs, seq(oid(sig_oid), params), tlv(0x03, b"\x00" + sig))
    return seq(tlv(0x0a, b"\x00"), tlv(0xa0, seq(oid(OID_BASIC), octets(basic))))

def carr(name, data):
    lines = []
    for i in range(0, len(data), 12):
        lines.append("    " + ", ".join("0x%02x" % b for b in data[i:i + 12]) + ",")
    return "static const uint8_t %s[%d] = {\n%s\n};\n" % (name, len(data), "\n".join(lines))

def main():
    ec_key = ec.generate_private_key(ec.SECP256R1())
    rsa_key = rsa.generate_private_key(65537, 2048)
    ec_name_hash = hashlib.sha256(b"ZeroOS OCSP EC CA").digest()
    rsa_name_hash = hashlib.sha256(b"ZeroOS OCSP RSA CA").digest()
    ec_kh = key_hash(ec_key.public_key())
    rsa_kh = key_hash(rsa_key.public_key())
    ec_responder = hashlib.sha1(ec_kh).digest()
    rsa_responder = hashlib.sha1(rsa_kh).digest()

    ec_singles = [single(ec_name_hash, ec_kh, 0x1001, "good"),
                  single(ec_name_hash, ec_kh, 0x1002, "revoked"),
                  single(ec_name_hash, ec_kh, 0x1003, "unknown")]
    rsa_singles = [single(rsa_name_hash, rsa_kh, 0x2001, "good"),
                   single(rsa_name_hash, rsa_kh, 0x2002, "revoked"),
                   single(rsa_name_hash, rsa_kh, 0x2003, "unknown")]
    ec_resp = basic_response(ec_key, OID_ECDSA_SHA256, ec_singles, ec_responder)
    rsa_resp = basic_response(rsa_key, OID_RSA_SHA256, rsa_singles, rsa_responder)

    unauth = ocsp.OCSPResponseBuilder.build_unsuccessful(ocsp.OCSPResponseStatus.UNAUTHORIZED).public_bytes(
        serialization.Encoding.DER)

    ec_pub = ec_key.public_key().public_numbers()
    rsa_pub = rsa_key.public_key().public_numbers()
    out = ["/* Generated by tools/zocsp_vectors.py: do not edit. */",
           "#define ZOCSP_NOW %dULL" % NOW,
           carr("ZOCSP_EC_KEY_HASH", ec_kh),
           carr("ZOCSP_RSA_KEY_HASH", rsa_kh),
           carr("ZOCSP_EC_NAME_HASH", ec_name_hash),
           carr("ZOCSP_RSA_NAME_HASH", rsa_name_hash),
           carr("ZOCSP_EC_X", ec_pub.x.to_bytes(32, "big")),
           carr("ZOCSP_EC_Y", ec_pub.y.to_bytes(32, "big")),
           carr("ZOCSP_RSA_N", rsa_pub.n.to_bytes(256, "big")),
           carr("ZOCSP_RSA_E", rsa_pub.e.to_bytes(3, "big")),
           carr("ZOCSP_EC_RESP", ec_resp),
           carr("ZOCSP_RSA_RESP", rsa_resp),
           carr("ZOCSP_UNAUTH_RESP", unauth)]
    with open(OUT, "w") as f:
        f.write("\n".join(out) + "\n")
    print("wrote", OUT, "ec", len(ec_resp), "rsa", len(rsa_resp), "unauth", len(unauth))

if __name__ == "__main__":
    main()
