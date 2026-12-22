#include <zeroos/desktop/zquic_crypto.h>

static int bit_get(const uint8_t *map, size_t i) {
    return (map[i >> 3] >> (i & 7u)) & 1u;
}

static void bit_set(uint8_t *map, size_t i, int v) {
    if (v)
        map[i >> 3] = (uint8_t)(map[i >> 3] | (1u << (i & 7u)));
    else
        map[i >> 3] = (uint8_t)(map[i >> 3] & ~(1u << (i & 7u)));
}

void zquic_crypto_rx_init(struct zquic_crypto_rx *rx) {
    zd_memset(rx, 0, sizeof(*rx));
}

int zquic_crypto_rx_insert(struct zquic_crypto_rx *rx, uint64_t offset,
                           const uint8_t *data, size_t len) {
    size_t skip = 0, rel, i;
    if (!rx || (!data && len))
        return -ZD_EINVAL;
    if (len == 0)
        return 0;
    if (len > (size_t)((~(uint64_t)0) - offset))
        return -ZD_EOVERFLOW;
    if (offset + len <= rx->delivered)
        return 0; /* entirely duplicate */
    if (offset < rx->delivered) {
        skip = (size_t)(rx->delivered - offset);
        offset = rx->delivered;
    }
    data += skip;
    len -= skip;
    rel = (size_t)(offset - rx->delivered);
    if (rel > ZQC_WINDOW || len > ZQC_WINDOW - rel)
        return -ZD_ENOSPC;
    /* Check every overlap before writing, so a conflict changes nothing. */
    for (i = 0; i < len; ++i) {
        if (bit_get(rx->have, rel + i) && rx->buf[rel + i] != data[i])
            return -ZD_EINVAL;
    }
    for (i = 0; i < len; ++i) {
        if (!bit_get(rx->have, rel + i)) {
            rx->buf[rel + i] = data[i];
            bit_set(rx->have, rel + i, 1);
        }
    }
    return 0;
}

size_t zquic_crypto_rx_ready(const struct zquic_crypto_rx *rx) {
    size_t n = 0;
    while (n < ZQC_WINDOW && bit_get(rx->have, n))
        ++n;
    return n;
}

int zquic_crypto_rx_read(struct zquic_crypto_rx *rx, uint8_t *out, size_t cap, size_t *n) {
    size_t ready, take, i;
    if (!rx || !n || (!out && cap))
        return -ZD_EINVAL;
    ready = zquic_crypto_rx_ready(rx);
    take = ready < cap ? ready : cap;
    if (take)
        zd_memcpy(out, rx->buf, take);
    zd_memmove(rx->buf, rx->buf + take, ZQC_WINDOW - take);
    for (i = 0; i < ZQC_WINDOW; ++i)
        bit_set(rx->have, i, i + take < ZQC_WINDOW ? bit_get(rx->have, i + take) : 0);
    rx->delivered += take;
    *n = take;
    return 0;
}

void zquic_crypto_tx_init(struct zquic_crypto_tx *tx) {
    tx->next_offset = 0;
}

int zquic_crypto_tx_frame(struct zquic_crypto_tx *tx, const uint8_t *data, size_t len,
                          struct zquic_frame *f) {
    if (!tx || !f || !data || len == 0)
        return -ZD_EINVAL;
    if (len > (size_t)((~(uint64_t)0) - tx->next_offset))
        return -ZD_EOVERFLOW;
    zd_memset(f, 0, sizeof(*f));
    f->type = ZQF_CRYPTO;
    f->u.crypto.offset = tx->next_offset;
    f->u.crypto.data = data;
    f->u.crypto.len = len;
    tx->next_offset += len;
    return 0;
}

int zquic_crypto_pump(struct zquic_crypto_rx *rx, struct ztls13_conn *c, uint8_t *scratch,
                      size_t scratch_cap, uint8_t *fin, size_t fin_cap, size_t *fin_len) {
    size_t n = 0;
    int r;
    if (!rx || !c || !scratch || !fin || !fin_len)
        return -ZD_EINVAL;
    if (scratch_cap < ZQC_WINDOW || fin_cap < ZTLS13_FIN_MAX)
        return -ZD_EINVAL;
    *fin_len = 0;
    if (zquic_crypto_rx_ready(rx) == 0)
        return 0;
    r = zquic_crypto_rx_read(rx, scratch, ZQC_WINDOW, &n);
    if (r)
        return r;
    r = ztls13_handshake_bytes(c, scratch, (uint32_t)n, fin, (uint32_t)fin_cap);
    if (r < 0)
        return r;
    *fin_len = (size_t)r;
    return 0;
}
