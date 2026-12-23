#!/usr/bin/env python3
"""Generate test_zquic_vec.h — QUIC v1 packet-protection golden vectors.

Independent reference implementation (python `cryptography`) of RFC 9001
packet protection: initial-secret derivation, header protection (AES-ECB
sample) and AEAD (AES-128-GCM, nonce = IV XOR packet number).  The
generator first asserts its own output against the RFC 9001 Appendix A
published values (A.1 key schedule, A.2 client Initial, A.3 server Initial
and the 1-RTT short-header sample), then writes the C arrays.

Run once:  python3 tools/zquic_vectors.py
"""
import hashlib
import hmac
import struct

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

INITIAL_SALT = bytes.fromhex("38762cf7f55934b34d179ae6a4c80cadccbb7f0a")

# ---- RFC 9001 Appendix A published values (aioquic cross-check) ----
RFC_A1_DCID = bytes.fromhex("8394c8f03e515708")
RFC_A1_CLIENT_SECRET = bytes.fromhex(
    "c00cf151ca5be075ed0ebfb5c80323c42d6b7db67881289af4008f1f6c357aea")
RFC_A1_CLIENT_KEY = bytes.fromhex("1f369613dd76d5467730efcbe3b1a22d")
RFC_A1_CLIENT_IV = bytes.fromhex("fa044b2f42a3fd3b46fb255c")
RFC_A1_CLIENT_HP = bytes.fromhex("9f50449e04a0e810283a1e9933adedd2")
RFC_A1_SERVER_SECRET = bytes.fromhex(
    "3c199828fd139efd216c155ad844cc81fb82fa8d7446fa7d78be803acdda951b")
RFC_A1_SERVER_KEY = bytes.fromhex("cf3a5331653c364c88f0f379b6067e37")
RFC_A1_SERVER_IV = bytes.fromhex("0ac1493ca1905853b0bba03e")
RFC_A1_SERVER_HP = bytes.fromhex("c206b8d9b9f0f37644430b490eeaa314")

RFC_A2_PLAIN_HEADER = bytes.fromhex("c300000001088394c8f03e5157080000449e00000002")
RFC_A2_PLAIN_PAYLOAD = bytes.fromhex(
    "060040f1010000ed0303ebf8fa56f12939b9584a3896472ec40bb863cfd3e868"
    "04fe3a47f06a2b69484c00000413011302010000c000000010000e00000b6578"
    "616d706c652e636f6dff01000100000a00080006001d00170018001000070005"
    "04616c706e000500050100000000003300260024001d00209370b2c9caa47fba"
    "baf4559fedba753de171fa71f50f1ce15d43e994ec74d748002b000302030400"
    "0d0010000e0403050306030203080408050806002d00020101001c0002400100"
    "3900320408ffffffffffffffff05048000ffff07048000ffff08011001048000"
    "75300901100f088394c8f03e51570806048000ffff") + bytes(917)
RFC_A2_ENCRYPTED_PACKET = bytes.fromhex(
    "c000000001088394c8f03e5157080000449e7b9aec34d1b1c98dd7689fb8ec11"
    "d242b123dc9bd8bab936b47d92ec356c0bab7df5976d27cd449f63300099f399"
    "1c260ec4c60d17b31f8429157bb35a1282a643a8d2262cad67500cadb8e7378c"
    "8eb7539ec4d4905fed1bee1fc8aafba17c750e2c7ace01e6005f80fcb7df6212"
    "30c83711b39343fa028cea7f7fb5ff89eac2308249a02252155e2347b63d58c5"
    "457afd84d05dfffdb20392844ae812154682e9cf012f9021a6f0be17ddd0c208"
    "4dce25ff9b06cde535d0f920a2db1bf362c23e596d11a4f5a6cf3948838a3aec"
    "4e15daf8500a6ef69ec4e3feb6b1d98e610ac8b7ec3faf6ad760b7bad1db4ba3"
    "485e8a94dc250ae3fdb41ed15fb6a8e5eba0fc3dd60bc8e30c5c4287e53805db"
    "059ae0648db2f64264ed5e39be2e20d82df566da8dd5998ccabdae053060ae6c"
    "7b4378e846d29f37ed7b4ea9ec5d82e7961b7f25a9323851f681d582363aa5f8"
    "9937f5a67258bf63ad6f1a0b1d96dbd4faddfcefc5266ba6611722395c906556"
    "be52afe3f565636ad1b17d508b73d8743eeb524be22b3dcbc2c7468d54119c74"
    "68449a13d8e3b95811a198f3491de3e7fe942b330407abf82a4ed7c1b311663a"
    "c69890f4157015853d91e923037c227a33cdd5ec281ca3f79c44546b9d90ca00"
    "f064c99e3dd97911d39fe9c5d0b23a229a234cb36186c4819e8b9c5927726632"
    "291d6a418211cc2962e20fe47feb3edf330f2c603a9d48c0fcb5699dbfe58964"
    "25c5bac4aee82e57a85aaf4e2513e4f05796b07ba2ee47d80506f8d2c25e50fd"
    "14de71e6c418559302f939b0e1abd576f279c4b2e0feb85c1f28ff18f58891ff"
    "ef132eef2fa09346aee33c28eb130ff28f5b766953334113211996d20011a198"
    "e3fc433f9f2541010ae17c1bf202580f6047472fb36857fe843b19f5984009dd"
    "c324044e847a4f4a0ab34f719595de37252d6235365e9b84392b061085349d73"
    "203a4a13e96f5432ec0fd4a1ee65accdd5e3904df54c1da510b0ff20dcc0c77f"
    "cb2c0e0eb605cb0504db87632cf3d8b4dae6e705769d1de354270123cb11450e"
    "fc60ac47683d7b8d0f811365565fd98c4c8eb936bcab8d069fc33bd801b03ade"
    "a2e1fbc5aa463d08ca19896d2bf59a071b851e6c239052172f296bfb5e724047"
    "90a2181014f3b94a4e97d117b438130368cc39dbb2d198065ae3986547926cd2"
    "162f40a29f0c3c8745c0f50fba3852e566d44575c29d39a03f0cda721984b6f4"
    "40591f355e12d439ff150aab7613499dbd49adabc8676eef023b15b65bfc5ca0"
    "6948109f23f350db82123535eb8a7433bdabcb909271a6ecbcb58b936a88cd4e"
    "8f2e6ff5800175f113253d8fa9ca8885c2f552e657dc603f252e1a8e308f76f0"
    "be79e2fb8f5d5fbbe2e30ecadd220723c8c0aea8078cdfcb3868263ff8f09400"
    "54da48781893a7e49ad5aff4af300cd804a6b6279ab3ff3afb64491c85194aab"
    "760d58a606654f9f4400e8b38591356fbf6425aca26dc85244259ff2b19c41b9"
    "f96f3ca9ec1dde434da7d2d392b905ddf3d1f9af93d1af5950bd493f5aa731b4"
    "056df31bd267b6b90a079831aaf579be0a39013137aac6d404f518cfd4684064"
    "7e78bfe706ca4cf5e9c5453e9f7cfd2b8b4c8d169a44e55c88d4a9a7f9474241"
    "e221af44860018ab0856972e194cd934")
RFC_A2_PN = 2

RFC_A3_PLAIN_HEADER = bytes.fromhex("c1000000010008f067a5502a4262b50040750001")
RFC_A3_PLAIN_PAYLOAD = bytes.fromhex(
    "02000000000600405a020000560303eefce7f7b37ba1d1632e96677825ddf739"
    "88cfc79825df566dc5430b9a045a1200130100002e00330024001d00209d3c94"
    "0d89690b84d08a60993c144eca684d1081287c834d5311bcf32bb9da1a002b00"
    "020304")
RFC_A3_ENCRYPTED_PACKET = bytes.fromhex(
    "cf000000010008f067a5502a4262b5004075c0d95a482cd0991cd25b0aac406a"
    "5816b6394100f37a1c69797554780bb38cc5a99f5ede4cf73c3ec2493a1839b3"
    "dbcba3f6ea46c5b7684df3548e7ddeb9c3bf9c73cc3f3bded74b562bfb19fb84"
    "022f8ef4cdd93795d77d06edbb7aaf2f58891850abbdca3d20398c276456cbc4"
    "2158407dd074ee")
RFC_A3_PN = 1

RFC_SHORT_PLAIN_HEADER = bytes.fromhex("41b01fd24a586a9cf30003")
RFC_SHORT_PLAIN_PAYLOAD = bytes.fromhex(
    "06003904000035000151805a4bebf5000020b098c8dc4183e4c182572e10ac3e"
    "2b88897e0524c8461847548bd2dffa2c0ae60008002a0004ffffffff")
RFC_SHORT_ENCRYPTED_PACKET = bytes.fromhex(
    "5db01fd24a586a9cf33dec094aaec6d6b4b7a5e15f5a3f05d06cf1ad0355c19d"
    "cce0807eecf7bf1c844a66e1ecd1f74b2a2d69bfd25d217833edd973246597bd"
    "5107ea15cb1e210045396afa602fe23432f4ab24ce251b")
RFC_SHORT_PN = 3
RFC_SHORT_SECRET = bytes.fromhex(
    "310281977cb8c1c1c1212d784b2d29e5a6489e23de848d370a5a2f9537f3a100")


def hkdf_extract(salt, ikm):
    return hmac.new(salt, ikm, hashlib.sha256).digest()


def hkdf_expand(prk, info, length):
    out = b""
    t = b""
    i = 1
    while len(out) < length:
        t = hmac.new(prk, t + info + bytes([i]), hashlib.sha256).digest()
        out += t
        i += 1
    return out[:length]


def hkdf_expand_label(secret, label, context, length):
    full = b"tls13 " + label
    info = struct.pack(">H", length) + bytes([len(full)]) + full + \
        bytes([len(context)]) + context
    return hkdf_expand(secret, info, length)


def derive_key_iv_hp(secret):
    return (hkdf_expand_label(secret, b"quic key", b"", 16),
            hkdf_expand_label(secret, b"quic iv", b"", 12),
            hkdf_expand_label(secret, b"quic hp", b"", 16))


def initial_secrets(dcid):
    initial = hkdf_extract(INITIAL_SALT, dcid)
    return (hkdf_expand_label(initial, b"client in", b"", 32),
            hkdf_expand_label(initial, b"server in", b"", 32))


def nonce_xor(iv, pn):
    pn12 = pn.to_bytes(12, "big")
    return bytes(a ^ b for a, b in zip(iv, pn12))


def header_protect(hp_key, sample, first, pn_bytes):
    """Returns (new_first, new_pn_bytes)."""
    ecb = Cipher(algorithms.AES(hp_key), modes.ECB()).encryptor()
    mask = ecb.update(sample) + ecb.finalize()
    if first & 0x80:
        new_first = first ^ (mask[0] & 0x0f)
    else:
        new_first = first ^ (mask[0] & 0x1f)
    new_pn = bytes(b ^ m for b, m in zip(pn_bytes, mask[1:1 + len(pn_bytes)]))
    return new_first, new_pn


def protect_packet(plain_header, plain_payload, pn, pn_len, key, iv, hp,
                   encrypted_offset):
    """Encrypts one packet: AEAD over payload with AAD = plain header.  The
    sample starts at encrypted_offset + 4 (RFC 9001 §5.4.2)."""
    aead = AESGCM(key)
    ct = aead.encrypt(nonce_xor(iv, pn), plain_payload, plain_header)
    packet = bytearray(plain_header + ct)
    sample = bytes(packet[encrypted_offset + 4:encrypted_offset + 20])
    new_first, new_pn = header_protect(hp, sample, packet[0],
                                       bytes(packet[encrypted_offset:
                                                     encrypted_offset + pn_len]))
    packet[0] = new_first
    packet[encrypted_offset:encrypted_offset + pn_len] = new_pn
    return bytes(packet)


def open_packet(packet, encrypted_offset, pn_len, pn, key, iv, hp):
    sample = bytes(packet[encrypted_offset + 4:encrypted_offset + 20])
    first, pn_bytes = header_protect(hp, sample, packet[0],
                                     bytes(packet[encrypted_offset:
                                                   encrypted_offset + pn_len]))
    header = bytearray(packet[:encrypted_offset + pn_len])
    header[0] = first
    header[encrypted_offset:encrypted_offset + pn_len] = pn_bytes
    aead = AESGCM(key)
    pt = aead.decrypt(nonce_xor(iv, pn),
                      bytes(packet[encrypted_offset + pn_len:]), bytes(header))
    return bytes(header), pt


def c_array(name, data, per_line=16):
    lines = ["static const uint8_t %s[%d] = {" % (name, len(data))]
    for i in range(0, len(data), per_line):
        chunk = data[i:i + per_line]
        lines.append("    " + " ".join("0x%02x," % b for b in chunk))
    lines.append("};")
    return "\n".join(lines)


def main():
    # ---- self-check against RFC 9001 Appendix A ----
    c_secret, s_secret = initial_secrets(RFC_A1_DCID)
    assert c_secret == RFC_A1_CLIENT_SECRET, c_secret.hex()
    assert s_secret == RFC_A1_SERVER_SECRET
    k, iv, hp = derive_key_iv_hp(c_secret)
    assert (k, iv, hp) == (RFC_A1_CLIENT_KEY, RFC_A1_CLIENT_IV, RFC_A1_CLIENT_HP)
    k, iv, hp = derive_key_iv_hp(s_secret)
    assert (k, iv, hp) == (RFC_A1_SERVER_KEY, RFC_A1_SERVER_IV, RFC_A1_SERVER_HP)

    ck, civ, chp = derive_key_iv_hp(c_secret)
    # A.2: client Initial, pn_len 4 at offset 9 (long header: 7 + dcid 8? no:
    # 1 first + 4 version + 1 dcid_len + 8 dcid + 1 scid_len + 1 token_len
    # + 2 length = 18? verify: plain header is 23 bytes with pn at 19..23)
    enc_off = len(RFC_A2_PLAIN_HEADER) - 4
    pkt = protect_packet(RFC_A2_PLAIN_HEADER, RFC_A2_PLAIN_PAYLOAD, RFC_A2_PN,
                         4, ck, civ, chp, enc_off)
    assert pkt == RFC_A2_ENCRYPTED_PACKET, "A.2 protect mismatch"
    hdr, pt = open_packet(RFC_A2_ENCRYPTED_PACKET, enc_off, 4, RFC_A2_PN,
                          ck, civ, chp)
    assert hdr == RFC_A2_PLAIN_HEADER and pt == RFC_A2_PLAIN_PAYLOAD

    sk, siv, shp = derive_key_iv_hp(s_secret)
    enc_off3 = len(RFC_A3_PLAIN_HEADER) - 2
    pkt = protect_packet(RFC_A3_PLAIN_HEADER, RFC_A3_PLAIN_PAYLOAD, RFC_A3_PN,
                         2, sk, siv, shp, enc_off3)
    assert pkt == RFC_A3_ENCRYPTED_PACKET, "A.3 protect mismatch"
    hdr, pt = open_packet(RFC_A3_ENCRYPTED_PACKET, enc_off3, 2, RFC_A3_PN,
                          sk, siv, shp)
    assert hdr == RFC_A3_PLAIN_HEADER and pt == RFC_A3_PLAIN_PAYLOAD

    shk, shiv, shhp = derive_key_iv_hp(RFC_SHORT_SECRET)
    enc_off4 = len(RFC_SHORT_PLAIN_HEADER) - 2
    pkt = protect_packet(RFC_SHORT_PLAIN_HEADER, RFC_SHORT_PLAIN_PAYLOAD,
                         RFC_SHORT_PN, 2, shk, shiv, shhp, enc_off4)
    assert pkt == RFC_SHORT_ENCRYPTED_PACKET, "short header protect mismatch"
    hdr, pt = open_packet(RFC_SHORT_ENCRYPTED_PACKET, enc_off4, 2, RFC_SHORT_PN,
                          shk, shiv, shhp)
    assert hdr == RFC_SHORT_PLAIN_HEADER and pt == RFC_SHORT_PLAIN_PAYLOAD

    print("RFC 9001 Appendix A: all vectors reproduced")

    # ---- emit C header ----
    out = ["/* Generated by tools/zquic_vectors.py — RFC 9001 Appendix A. */",
           "#ifndef TEST_ZQUIC_VEC_H",
           "#define TEST_ZQUIC_VEC_H", ""]
    out.append("#define ZQUIC_RFC_SALT \"" + INITIAL_SALT.hex() + "\"")
    out.append("#define ZQV_A2_PN %du" % RFC_A2_PN)
    out.append("#define ZQV_A3_PN %du" % RFC_A3_PN)
    out.append("#define ZQV_SH_PN %du" % RFC_SHORT_PN)
    out.append(c_array("ZQV_A1_DCID", RFC_A1_DCID))
    out.append(c_array("ZQV_A1_CLIENT_SECRET", RFC_A1_CLIENT_SECRET))
    out.append(c_array("ZQV_A1_CLIENT_KEY", RFC_A1_CLIENT_KEY))
    out.append(c_array("ZQV_A1_CLIENT_IV", RFC_A1_CLIENT_IV))
    out.append(c_array("ZQV_A1_CLIENT_HP", RFC_A1_CLIENT_HP))
    out.append(c_array("ZQV_A1_SERVER_SECRET", RFC_A1_SERVER_SECRET))
    out.append(c_array("ZQV_A1_SERVER_KEY", RFC_A1_SERVER_KEY))
    out.append(c_array("ZQV_A1_SERVER_IV", RFC_A1_SERVER_IV))
    out.append(c_array("ZQV_A1_SERVER_HP", RFC_A1_SERVER_HP))
    out.append(c_array("ZQV_A2_PLAIN_HEADER", RFC_A2_PLAIN_HEADER))
    out.append(c_array("ZQV_A2_PLAIN_PAYLOAD", RFC_A2_PLAIN_PAYLOAD))
    out.append(c_array("ZQV_A2_PACKET", RFC_A2_ENCRYPTED_PACKET))
    out.append(c_array("ZQV_A3_PLAIN_HEADER", RFC_A3_PLAIN_HEADER))
    out.append(c_array("ZQV_A3_PLAIN_PAYLOAD", RFC_A3_PLAIN_PAYLOAD))
    out.append(c_array("ZQV_A3_PACKET", RFC_A3_ENCRYPTED_PACKET))
    out.append(c_array("ZQV_SH_SECRET", RFC_SHORT_SECRET))
    out.append(c_array("ZQV_SH_PLAIN_HEADER", RFC_SHORT_PLAIN_HEADER))
    out.append(c_array("ZQV_SH_PLAIN_PAYLOAD", RFC_SHORT_PLAIN_PAYLOAD))
    out.append(c_array("ZQV_SH_PACKET", RFC_SHORT_ENCRYPTED_PACKET))
    out.append("")
    out.append("#endif")
    with open("userspace/desktop/tests/test_zquic_vec.h", "w") as f:
        f.write("\n".join(out) + "\n")
    print("wrote userspace/desktop/tests/test_zquic_vec.h")


if __name__ == "__main__":
    main()
