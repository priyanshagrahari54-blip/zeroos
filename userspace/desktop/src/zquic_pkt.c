#include <zeroos/desktop/zquic_pkt.h>

void zquic_kspace_init(struct zquic_kspace *s) {
    zd_memset(s, 0, sizeof(*s));
}

static void wipe_keys(struct zquic_kspace *s) {
    zd_memset(&s->tx, 0, sizeof(s->tx));
    zd_memset(&s->rx, 0, sizeof(s->rx));
    s->have_keys = 0;
}

int zquic_kspace_install(struct zquic_kspace *s, const uint8_t tx_secret[32],
                        const uint8_t rx_secret[32]) {
    if (!s || !tx_secret || !rx_secret)
        return -ZD_EINVAL;
    if (s->have_keys || s->discarded)
        return -ZD_ESTATE;
    if (zquic_keys_from_secret(&s->tx, tx_secret) != 0 ||
        zquic_keys_from_secret(&s->rx, rx_secret) != 0) {
        wipe_keys(s);
        return -ZD_EINVAL;
    }
    s->have_keys = 1;
    return 0;
}

int zquic_kspace_install_initial(struct zquic_kspace *s, const uint8_t *dcid, size_t dcid_len,
                                int client) {
    uint8_t c[32], sv[32];
    int r;
    if (!s || !dcid)
        return -ZD_EINVAL;
    if (zquic_initial_secret(c, dcid, dcid_len, 1) != 0 ||
        zquic_initial_secret(sv, dcid, dcid_len, 0) != 0) {
        r = -ZD_EINVAL;
    } else if (client) {
        r = zquic_kspace_install(s, c, sv);
    } else {
        r = zquic_kspace_install(s, sv, c);
    }
    zd_memset(c, 0, sizeof(c));
    zd_memset(sv, 0, sizeof(sv));
    return r;
}

static int install_from_ztls(struct zquic_kspace *s, const struct ztls13_conn *c, int client,
                             int app) {
    uint8_t cs[32], ss[32];
    int r;
    if (!s || !c)
        return -ZD_EINVAL;
    r = app ? ztls13_app_secrets(c, cs, ss) : ztls13_hs_secrets(c, cs, ss);
    if (r == 0) {
        /* client sends with client_traffic, receives server_traffic */
        r = client ? zquic_kspace_install(s, cs, ss) : zquic_kspace_install(s, ss, cs);
    }
    zd_memset(cs, 0, sizeof(cs));
    zd_memset(ss, 0, sizeof(ss));
    return r;
}

int zquic_kspace_install_hs(struct zquic_kspace *s, const struct ztls13_conn *c, int client) {
    return install_from_ztls(s, c, client, 0);
}

int zquic_kspace_install_app(struct zquic_kspace *s, const struct ztls13_conn *c, int client) {
    return install_from_ztls(s, c, client, 1);
}

int zquic_kspace_discard(struct zquic_kspace *s) {
    if (!s)
        return -ZD_EINVAL;
    wipe_keys(s);
    s->discarded = 1;
    return 0;
}

/* Smallest encoding (1..4 bytes) whose range covers twice the unacked gap
 * (RFC 9000 appendix A.2).  With no acknowledgement the gap is pn + 1. */
static int pn_len_for(uint64_t pn, int have_acked, uint64_t largest_acked, uint32_t *len) {
    uint64_t gap;
    uint32_t n;
    if (have_acked) {
        if (pn <= largest_acked)
            return -ZD_EINVAL;
        gap = pn - largest_acked;
    } else {
        gap = pn + 1;
    }
    if (gap > ((uint64_t)1 << 31))
        return -ZD_EOVERFLOW;
    for (n = 1; n <= 4; ++n) {
        if ((((uint64_t)1) << (8 * n)) > 2 * gap) {
            *len = n;
            return 0;
        }
    }
    return -ZD_EOVERFLOW;
}

int zquic_kspace_next_pn(const struct zquic_kspace *s, uint64_t *pn, uint32_t *pn_len) {
    int r;
    if (!s || !pn || !pn_len)
        return -ZD_EINVAL;
    if (!s->have_keys)
        return -ZD_ESTATE;
    if (s->next_tx > ZQUIC_VARINT_MAX)
        return -ZD_EOVERFLOW;
    r = pn_len_for(s->next_tx, s->have_acked, s->largest_acked, pn_len);
    if (r != 0)
        return r;
    *pn = s->next_tx;
    return 0;
}

int zquic_kspace_seal(struct zquic_kspace *s, const uint8_t *hdr, size_t hdr_len, uint64_t pn,
                     uint32_t pn_len, const uint8_t *pt, size_t pt_len, uint8_t *out,
                     size_t cap) {
    uint32_t need;
    int r;
    if (!s || !hdr || hdr_len == 0 || !out)
        return -ZD_EINVAL;
    if (!s->have_keys)
        return -ZD_ESTATE;
    if (pn != s->next_tx)
        return -ZD_EINVAL;
    r = pn_len_for(pn, s->have_acked, s->largest_acked, &need);
    if (r != 0)
        return r;
    if (pn_len < need || pn_len > 4)
        return -ZD_EINVAL;
    r = zquic_protect(&s->tx, hdr, hdr_len, pn, pn_len, pt, pt_len, out, cap);
    if (r < 0)
        return r;
    s->next_tx = pn + 1;
    return r;
}

int zquic_kspace_open(struct zquic_kspace *s, uint8_t *pkt, size_t pkt_len, size_t pn_off,
                     uint64_t *pn_out, uint8_t *pt, size_t cap, size_t *pt_len) {
    uint64_t pn = 0, expected;
    uint64_t shift;
    uint64_t d;
    uint8_t reserved;
    int r;
    if (!s || !pkt || !pn_out || !pt_len)
        return -ZD_EINVAL;
    if (!s->have_keys)
        return -ZD_ESTATE;
    expected = s->have_rx ? s->largest_rx + 1 : 0;
    r = zquic_unprotect(&s->rx, pkt, pkt_len, pn_off, expected, &pn, pt, cap, pt_len);
    if (r != 0)
        return r;
    /* reserved bits are protected, so they are only meaningful after
     * unprotect; key phase (short header) is not supported */
    reserved = (pkt[0] & 0x80) ? 0x0c : 0x1c; /* long: 0x0c; short: 0x18 + key phase 0x04 */
    if (pkt[0] & reserved)
        return -ZD_EINVAL;
    /* replay window: only accepted packets move it */
    if (!s->have_rx) {
        s->have_rx = 1;
        s->largest_rx = pn;
        s->rx_win = 1;
    } else if (pn > s->largest_rx) {
        shift = pn - s->largest_rx;
        s->rx_win = shift >= ZQP_REPLAY_BITS ? 0 : (s->rx_win << shift);
        s->rx_win |= 1;
        s->largest_rx = pn;
    } else {
        d = s->largest_rx - pn;
        if (d >= ZQP_REPLAY_BITS)
            return 1;
        if ((s->rx_win >> d) & 1)
            return 1;
        s->rx_win |= (uint64_t)1 << d;
    }
    *pn_out = pn;
    return 0;
}

int zquic_kspace_on_acked(struct zquic_kspace *s, uint64_t pn) {
    if (!s)
        return -ZD_EINVAL;
    if (pn >= s->next_tx)
        return -ZD_EINVAL;
    if (!s->have_acked || pn > s->largest_acked) {
        s->have_acked = 1;
        s->largest_acked = pn;
    }
    return 0;
}

int zquic_short_hdr_put(uint8_t *out, size_t cap, const uint8_t *dcid, size_t dcid_len) {
    size_t i;
    if (!out || (!dcid && dcid_len) || dcid_len > ZQUIC_CID_MAX)
        return -ZD_EINVAL;
    if (cap < 1 + dcid_len)
        return -ZD_EOVERFLOW;
    out[0] = 0x40;
    for (i = 0; i < dcid_len; ++i)
        out[1 + i] = dcid[i];
    return (int)(1 + dcid_len);
}

int zquic_short_parse(const uint8_t *pkt, size_t len, size_t dcid_len, size_t *pn_off) {
    if (!pkt || !pn_off || dcid_len > ZQUIC_CID_MAX)
        return -ZD_EINVAL;
    if (len < 1 + dcid_len + 4 + ZQUIC_TAG_LEN)
        return -ZD_EINVAL;
    if (pkt[0] & 0x80)
        return -ZD_EINVAL;
    if ((pkt[0] & 0x40) == 0)
        return -ZD_EINVAL;
    *pn_off = 1 + dcid_len;
    return 0;
}
