#ifndef ZEROOS_VERIFY_CORE_H
#define ZEROOS_VERIFY_CORE_H

/*
 * ZEROOS Stage 6 verification core: dependency-free cryptographic primitives
 * for signed package/update trust.
 *
 * This module is the platform's *verification* layer, not a toolkit:
 *
 *   - SHA-256 and SHA-512 (FIPS 180-4) for content digests;
 *   - Ed25519 signature verification (RFC 8032) for package/update manifests
 *     and the anti-rollback state, using a trusted-root public key table;
 *   - anti-rollback state: a monotonically increasing generation number plus
 *     an Ed25519 signature over that state;
 *   - an audit hash-chain: each record binds the previous chain hash, a
 *     sequence number and the record payload, so truncation, reordering and
 *     tampering are detectable.
 *
 * The module performs NO signing (signing keys never enter the OS); callers
 * supply signatures produced by the release infrastructure. All public
 * functions are deterministic and safe to call from host tests and from the
 * kernel alike. No dynamic allocation, no libc, no floating point.
 *
 * Error codes (negative values):
 *   ZEROOS_VERIFY_OK       0   success
 *   ZEROOS_VERIFY_EINVAL   -22 invalid argument / malformed input
 *   ZEROOS_VERIFY_EVERIFY  -3  digest or signature verification failed
 *   ZEROOS_VERIFY_EROLLBACK -4  anti-rollback: presented generation is not
 *                               newer than the accepted generation
 *   ZEROOS_VERIFY_ENOKEY   -5  no trusted key (zero-length key material)
 *   ZEROOS_VERIFY_ENOSPACE -28 output buffer too small / capacity exceeded
 */

#include "types.h"

#define ZEROOS_SHA256_LEN 32U
#define ZEROOS_SHA512_LEN 64U
#define ZEROOS_ED25519_PUBLIC_LEN 32U
#define ZEROOS_ED25519_PRIVATE_SEED_LEN 32U
#define ZEROOS_ED25519_SIGNATURE_LEN 64U
#define ZEROOS_VERIFY_MAX_ROOTS 8U
#define ZEROOS_VERIFY_MAX_AUDIT 64U
#define ZEROOS_VERIFY_HASH_LEN ZEROOS_SHA256_LEN
#define ZEROOS_VERIFY_PAYLOAD_MAX 256U

#define ZEROOS_VERIFY_OK 0
#define ZEROOS_VERIFY_EINVAL (-22)
#define ZEROOS_VERIFY_EVERIFY (-3)
#define ZEROOS_VERIFY_EROLLBACK (-4)
#define ZEROOS_VERIFY_ENOKEY (-5)
#define ZEROOS_VERIFY_ENOSPACE (-28)

/* ---- SHA-256 ---------------------------------------------------------- */

struct zeroos_sha256_ctx {
    uint32_t state[8];
    uint64_t length_bits;
    uint8_t buffer[64];
    uint32_t buffered;
};

void zeroos_sha256_init(struct zeroos_sha256_ctx *ctx);
void zeroos_sha256_update(struct zeroos_sha256_ctx *ctx, const uint8_t *data,
                          uint64_t length);
void zeroos_sha256_final(struct zeroos_sha256_ctx *ctx,
                         uint8_t digest[ZEROOS_SHA256_LEN]);
void zeroos_sha256(const uint8_t *data, uint64_t length,
                   uint8_t digest[ZEROOS_SHA256_LEN]);

/* ---- SHA-512 ---------------------------------------------------------- */

struct zeroos_sha512_ctx {
    uint64_t state[8];
    uint64_t length_bits_low;
    uint64_t length_bits_high;
    uint8_t buffer[128];
    uint32_t buffered;
};

void zeroos_sha512_init(struct zeroos_sha512_ctx *ctx);
void zeroos_sha512_update(struct zeroos_sha512_ctx *ctx, const uint8_t *data,
                          uint64_t length);
void zeroos_sha512_final(struct zeroos_sha512_ctx *ctx,
                         uint8_t digest[ZEROOS_SHA512_LEN]);
void zeroos_sha512(const uint8_t *data, uint64_t length,
                   uint8_t digest[ZEROOS_SHA512_LEN]);

/* ---- Ed25519 verification (RFC 8032) ---------------------------------- */

/* Returns ZEROOS_VERIFY_OK when `signature` is a valid Ed25519 signature by
 * `public_key` over `message`, ZEROOS_VERIFY_EVERIFY when it is not (any
 * invalid point encoding, non-canonical scalar, wrong key and tampered
 * message all land here), and ZEROOS_VERIFY_EINVAL for NULL arguments. */
int zeroos_ed25519_verify(const uint8_t public_key[ZEROOS_ED25519_PUBLIC_LEN],
                          const uint8_t *message, uint64_t message_len,
                          const uint8_t signature[ZEROOS_ED25519_SIGNATURE_LEN]);

/* Double-SHA-256 of `data` (Bitcoin-style checksum used by ZEROOS manifests
 * for compact integrity fields). */
void zeroos_verify_checksum(const uint8_t *data, uint64_t length,
                            uint8_t digest[ZEROOS_SHA256_LEN]);

/* ---- Trusted roots ---------------------------------------------------- */

struct zeroos_verify_root {
    uint8_t key_id[16U];
    uint8_t public_key[ZEROOS_ED25519_PUBLIC_LEN];
    uint8_t valid;
};

struct zeroos_verify_roots {
    struct zeroos_verify_root keys[ZEROOS_VERIFY_MAX_ROOTS];
    uint32_t count;
};

void zeroos_verify_roots_init(struct zeroos_verify_roots *roots);
/* Adds a trusted root. Duplicate key_id or a zero public key is rejected
 * (EINVAL); a full table returns ENOSPACE. */
int zeroos_verify_roots_add(struct zeroos_verify_roots *roots,
                            const uint8_t key_id[16U],
                            const uint8_t public_key[ZEROOS_ED25519_PUBLIC_LEN]);
/* Revokes a trusted root by key_id. Returns 0 when removed, EINVAL when the
 * key is not present. */
int zeroos_verify_roots_revoke(struct zeroos_verify_roots *roots,
                               const uint8_t key_id[16U]);
const struct zeroos_verify_root *
zeroos_verify_roots_find(const struct zeroos_verify_roots *roots,
                         const uint8_t key_id[16U]);

/* ---- Signed manifest -------------------------------------------------- */

/*
 * A signed package/update manifest. Layout of the signed message is a fixed
 * canonical byte string built from these fields (see verify_core.c); the
 * signature is Ed25519 over that canonical encoding. `sequence` is the
 * monotonic release generation and must be strictly greater than the
 * accepted anti-rollback state.
 */
struct zeroos_verify_manifest {
    uint8_t key_id[16U];
    uint32_t sequence;
    uint32_t version_code;
    uint8_t digest[ZEROOS_SHA256_LEN];  /* artifact digest */
    uint8_t payload[ZEROOS_VERIFY_PAYLOAD_MAX];  /* signed descriptor */
    uint32_t payload_len;
    uint8_t signature[ZEROOS_ED25519_SIGNATURE_LEN];
};

/* Descriptor pointer variant for descriptors of any length up to
 * ZEROOS_VERIFY_PAYLOAD_MAX: the record (name/version) is bound inside the
 * signed bytes without copying it through a fixed inline buffer. */
struct zeroos_verify_manifest_ref {
    uint8_t key_id[16U];
    uint32_t sequence;
    uint32_t version_code;
    uint8_t digest[ZEROOS_SHA256_LEN];
    const uint8_t *payload;
    uint32_t payload_len;
    uint8_t signature[ZEROOS_ED25519_SIGNATURE_LEN];
};

/* Canonical signed-message encoding:
 *   "ZEROOS-MANIFEST-v1\n" || key_id[16] || BE32(sequence) ||
 *   BE32(version_code) || BE32(payload_len) || digest[32] || payload.
 * Exported for release tooling that signs manifests without linking this
 * module; `out` must hold ZEROOS_VERIFY_MANIFEST_MSG_MAX bytes. Returns the
 * encoded length, or ZEROOS_VERIFY_EINVAL. */
#define ZEROOS_VERIFY_MANIFEST_TAG_LEN 19U
#define ZEROOS_VERIFY_MANIFEST_MSG_MAX (ZEROOS_VERIFY_MANIFEST_TAG_LEN + 16U + 12U + \
                                        ZEROOS_SHA256_LEN + ZEROOS_VERIFY_PAYLOAD_MAX)
int zeroos_verify_manifest_message(
    const struct zeroos_verify_manifest *manifest,
    uint8_t out[ZEROOS_VERIFY_MANIFEST_MSG_MAX]);
int zeroos_verify_manifest_ref_message(
    const struct zeroos_verify_manifest_ref *manifest,
    uint8_t out[ZEROOS_VERIFY_MANIFEST_MSG_MAX]);

/* Verify a manifest against the trusted roots and the anti-rollback state.
 * `manifest->payload` is a signed descriptor (metadata) carried by the
 * manifest; `body` is the artifact it describes (package archive / update
 * image) and is bound by `manifest->digest`. On success the anti-rollback
 * state advances to `manifest->sequence`. On any failure the anti-rollback
 * state and all outputs are unchanged. Returns OK, EVERIFY (digest or
 * signature), EROLLBACK (sequence not newer), ENOKEY (unknown key_id) or
 * EINVAL. */
struct zeroos_verify_state {
    uint32_t sequence;                   /* last accepted generation */
    uint8_t chain_hash[ZEROOS_VERIFY_HASH_LEN]; /* audit chain head */
    uint8_t reserved[28];
};

void zeroos_verify_state_init(struct zeroos_verify_state *state);

/* Verify `payload` against its digest first (cheap), then the manifest
 * signature and the anti-rollback sequence. Returns ZEROOS_VERIFY_OK,
 * ZEROOS_VERIFY_EVERIFY (digest or signature), ZEROOS_VERIFY_EROLLBACK
 * (sequence not newer), ZEROOS_VERIFY_ENOKEY (unknown key_id) or EINVAL. */
int zeroos_verify_manifest(const struct zeroos_verify_roots *roots,
                           struct zeroos_verify_state *state,
                           const struct zeroos_verify_manifest *manifest,
                           const uint8_t *body, uint32_t body_len);

/* Same contract as zeroos_verify_manifest, for callers that already hold
 * the artifact's SHA-256 (streamed hashing, or a stored digest as in the
 * desktop package table) instead of the artifact bytes. */
int zeroos_verify_manifest_digest(const struct zeroos_verify_roots *roots,
                                  struct zeroos_verify_state *state,
                                  const struct zeroos_verify_manifest *manifest,
                                  const uint8_t body_digest[ZEROOS_SHA256_LEN]);

/* Pointer-descriptor equivalents of the two functions above. */
int zeroos_verify_manifest_ref(const struct zeroos_verify_roots *roots,
                               struct zeroos_verify_state *state,
                               const struct zeroos_verify_manifest_ref *manifest,
                               const uint8_t *body, uint32_t body_len);
int zeroos_verify_manifest_ref_digest(
    const struct zeroos_verify_roots *roots,
    struct zeroos_verify_state *state,
    const struct zeroos_verify_manifest_ref *manifest,
    const uint8_t body_digest[ZEROOS_SHA256_LEN]);

/* ---- Signed anti-rollback state --------------------------------------- */

/*
 * Anti-rollback state is also persisted as a signed blob so a rollback of
 * the state file itself is detected: {sequence, state_hash, signature}.
 * `zeroos_verify_state_verify` accepts a blob only when the sequence is
 * >= the in-memory accepted sequence, the signature is valid and the
 * state_hash matches the current chain head (or is the all-zero genesis for
 * the initial state). */
struct zeroos_verify_state_blob {
    uint32_t sequence;
    uint8_t state_hash[ZEROOS_VERIFY_HASH_LEN];
    uint8_t signature[ZEROOS_ED25519_SIGNATURE_LEN];
};

int zeroos_verify_state_sign_message(uint32_t sequence,
                                     const uint8_t state_hash[ZEROOS_VERIFY_HASH_LEN],
                                     uint8_t out[64U + ZEROOS_VERIFY_HASH_LEN]);
int zeroos_verify_state_verify(const struct zeroos_verify_roots *roots,
                               const struct zeroos_verify_state *state,
                               const struct zeroos_verify_state_blob *blob);

/* ---- Audit hash chain ------------------------------------------------- */

struct zeroos_verify_audit_record {
    uint32_t sequence;
    uint8_t prev_hash[ZEROOS_VERIFY_HASH_LEN];
    uint8_t payload_digest[ZEROOS_VERIFY_HASH_LEN];
    uint8_t chain_hash[ZEROOS_VERIFY_HASH_LEN];
};

struct zeroos_verify_audit {
    struct zeroos_verify_audit_record records[ZEROOS_VERIFY_MAX_AUDIT];
    uint32_t count;
    uint8_t head[ZEROOS_VERIFY_HASH_LEN];
};

void zeroos_verify_audit_init(struct zeroos_verify_audit *audit);
/* Append a record binding `prev_hash` and the payload digest into a new
 * chain hash. Returns OK, EINVAL on NULL, or ENOSPACE when the bounded
 * table is full (no partial record is stored). */
int zeroos_verify_audit_append(struct zeroos_verify_audit *audit,
                               const uint8_t payload_digest[ZEROOS_VERIFY_HASH_LEN],
                               struct zeroos_verify_audit_record *record_out);
/* Verify the whole chain from genesis (all-zero prev_hash) in sequence. */
int zeroos_verify_audit_verify(const struct zeroos_verify_audit *audit);

/* Deterministic self-test over published vectors (SHA-2 FIPS 180-4, Ed25519
 * RFC 8032 section 7.1). Returns 0 on success. */
int zeroos_verify_core_self_test(void);

#endif /* ZEROOS_VERIFY_CORE_H */
