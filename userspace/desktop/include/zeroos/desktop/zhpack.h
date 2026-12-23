#ifndef ZEROOS_DESKTOP_ZHPACK_H
#define ZEROOS_DESKTOP_ZHPACK_H

/* HPACK header compression (RFC 7541) for HTTP/2 (zhttp2).
 *
 * Decoder: complete format support -- indexed, literal with/without/never
 * indexing, dynamic table size updates, static table (Appendix A), Huffman
 * strings (Appendix B) with EOS-padding checks, bounded integers.
 * Encoder: literal-without-indexing representation with Huffman strings when
 * shorter; no dynamic-table inserts (a legal, decodable choice).
 *
 * RAM: struct zhpack_dec ~ 4.9 KB (4 KB byte ring + 128 entries). */

#include <zeroos/desktop/common.h>

#define ZHPACK_STATIC_COUNT 61
#define ZHPACK_RING 4096       /* dynamic table byte storage (= max size) */
#define ZHPACK_MAX_DYN 128     /* 4096 / 32: every entry costs >= 32 bytes */
#define ZHPACK_ENTRY_OVERHEAD 32

struct zhpack_hdr {
    const uint8_t *name; /* points into the caller's output buffer */
    uint32_t name_len;
    const uint8_t *value;
    uint32_t value_len;
};

/* Decoded header list storage, owned by the caller. */
struct zhpack_out {
    uint8_t buf[8192];           /* decoded names and values, back to back */
    uint32_t used;
    struct zhpack_hdr hdrs[64];
    uint32_t count;
};

struct zhpack_dyn_entry {
    uint32_t seq;       /* insertion sequence number */
    uint32_t off;       /* offset of the name bytes in the ring */
    uint16_t name_len;
    uint16_t value_len; /* values up to 4 KB fit in 16 bits */
};

struct zhpack_dec {
    uint8_t ring[ZHPACK_RING];
    uint32_t ring_start; /* offset of the oldest byte */
    uint32_t ring_used;  /* bytes of name+value in use */
    struct zhpack_dyn_entry ent[ZHPACK_MAX_DYN];
    uint32_t first_seq;  /* oldest live sequence number */
    uint32_t next_seq;   /* next sequence number to assign */
    uint32_t size;       /* RFC 7541 4.1 size: sum of (n+v+32) */
    uint32_t max_size;   /* current table size (<= limit) */
    uint32_t limit;      /* SETTINGS_HEADER_TABLE_SIZE from our side */
};

/* Sets the decoder table limit (SETTINGS_HEADER_TABLE_SIZE); capped at 4096. */
void zhpack_dec_init(struct zhpack_dec *d, uint32_t limit);
int zhpack_dec_set_limit(struct zhpack_dec *d, uint32_t limit);

/* Decodes one complete header block (HEADERS + CONTINUATION payloads joined
 * by the caller). Errors: -ZD_EINVAL malformed block, -ZD_EOVERFLOW output
 * or index beyond the table, -ZD_ESTATE a dynamic table size update after a
 * header field (RFC 7541 4.2). All errors are COMPRESSION_ERROR at HTTP/2
 * level; the connection must be closed on any of them. */
int zhpack_decode(struct zhpack_dec *d, const uint8_t *block, uint32_t len,
                  struct zhpack_out *out);

/* Encodes one header as "literal without indexing" (RFC 7541 6.2.2).
 * Returns bytes written, or -ZD_EOVERFLOW if cap is too small, or -ZD_EINVAL.
 * Names must be lowercase per RFC 7540 8.1.2. */
int zhpack_encode_literal(uint8_t *out, uint32_t cap, const uint8_t *name,
                          uint32_t name_len, const uint8_t *value, uint32_t value_len);

/* Huffman helpers (exposed for tests and for zhttp2 diagnostics). */
int zhpack_huff_encode(uint8_t *out, uint32_t cap, const uint8_t *in, uint32_t len);
int zhpack_huff_decode(uint8_t *out, uint32_t cap, const uint8_t *in, uint32_t len,
                       uint32_t *out_len);

#endif
