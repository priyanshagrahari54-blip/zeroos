#ifndef ZEROOS_DESKTOP_UPDATE_TEST_CRYPTO_H
#define ZEROOS_DESKTOP_UPDATE_TEST_CRYPTO_H

/* Test-only deterministic Ed25519 key and signing helpers. The seed is a
 * published RFC 8032 vector, not a production trust key. Signer objects are
 * linked only into the hosted desktop-tests binary. */
#include <zeroos/desktop/update.h>
#include <ed25519.h>

static const uint8_t zd_test_update_seed[32] = {
    0x9d,0x61,0xb1,0x9d,0xef,0xfd,0x5a,0x60,
    0xba,0x84,0x4a,0xf4,0x92,0xec,0x2c,0xc4,
    0x44,0x49,0xc5,0x69,0x7b,0x32,0x69,0x19,
    0x70,0x3b,0xac,0x03,0x1c,0xae,0x7f,0x60
};
static const uint8_t zd_test_update_payload[] = {
    'Z','E','R','O','O','S','-','T','E','S','T',0x01,0x7f
};

static int zd_test_update_set_key(struct zd_update *u) {
    uint8_t public_key[32], private_key[64];
    int rc;
    if (!u)
        return -22;
    ed25519_create_keypair(public_key, private_key, zd_test_update_seed);
    rc = zd_update_set_trust_key(u, public_key);
    for (uint32_t i = 0; i < sizeof(private_key); ++i)
        private_key[i] = 0;
    return rc;
}

static int zd_test_update_sign(const char *version, const uint8_t *payload,
                                uint32_t payload_len,
                                uint8_t signature[ZD_UPDATE_SIGNATURE_LEN]) {
    uint8_t public_key[32], private_key[64];
    uint8_t message[ZD_UPDATE_SIGNED_MESSAGE_MAX];
    uint32_t message_len = 0;
    int rc;
    if (!version || !payload || !signature)
        return -22;
    ed25519_create_keypair(public_key, private_key, zd_test_update_seed);
    rc = zd_update_signed_message_encode(version, payload, payload_len,
                                         message, sizeof(message),
                                         &message_len);
    if (rc == 0)
        ed25519_sign(signature, message, message_len,
                     public_key, private_key);
    for (uint32_t i = 0; i < sizeof(private_key); ++i)
        private_key[i] = 0;
    for (uint32_t i = 0; i < sizeof(message); ++i)
        message[i] = 0;
    return rc;
}

static int zd_test_update_authenticate(struct zd_update *u) {
    uint8_t signature[ZD_UPDATE_SIGNATURE_LEN];
    int rc;
    if (!u)
        return -22;
    rc = zd_test_update_sign(u->version, zd_test_update_payload,
                             sizeof(zd_test_update_payload), signature);
    if (rc == 0)
        rc = zd_update_verify_signed_payload(
            u, u->version, zd_test_update_payload,
            sizeof(zd_test_update_payload), signature);
    for (uint32_t i = 0; i < sizeof(signature); ++i)
        signature[i] = 0;
    return rc;
}

static int zd_test_update_verify_ok(struct zd_update *u) {
    int rc = zd_test_update_authenticate(u);
    return rc < 0 ? rc : zd_update_event(u, ZD_UPD_EV_VERIFY_OK);
}

#endif
