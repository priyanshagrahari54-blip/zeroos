#include <zeroos/desktop/zquic_conn.h>

/* ---- small helpers ---------------------------------------------------- */

static uint64_t u64_min(uint64_t a, uint64_t b) {
    return a < b ? a : b;
}

static int ack_eliciting(uint64_t type) {
    if (type == ZQF_PADDING || type == ZQF_ACK || type == ZQF_ACK_ECN)
        return 0;
    if (type == ZQF_CONNECTION_CLOSE_TRANSPORT || type == ZQF_CONNECTION_CLOSE_APP)
        return 0;
    return 1;
}

/* RFC 9000 12.4: which frames may appear before 1-RTT keys. */
static int allowed_before_app(uint64_t type) {
    return type == ZQF_PADDING || type == ZQF_PING || type == ZQF_ACK || type == ZQF_ACK_ECN ||
           type == ZQF_CRYPTO || type == ZQF_CONNECTION_CLOSE_TRANSPORT;
}

static void close_conn(struct zquic_conn *c, uint64_t code) {
    if (c->state != ZQC_CLOSED) {
        c->state = ZQC_CLOSED;
        c->close_pending_error = 1;
        c->close_error = code;
    }
}

static int lvl_ready(const struct zquic_conn *c, int lvl) {
    return c->lv[lvl].ks.have_keys;
}

/* Finds a parameter in the encoded transport parameters (RFC 9000 18).
 * Returns 1 and the value, 0 when absent, -ZD_EINVAL when malformed. */
static int tp_get(const uint8_t *tp, size_t len, uint64_t want, uint64_t *val) {
    size_t p = 0;
    int found = 0;
    while (p < len) {
        uint64_t id, vl, v;
        int n = zquic_varint_get(tp + p, len - p, &id);
        if (n == 0)
            return -ZD_EINVAL;
        p += (size_t)n;
        n = zquic_varint_get(tp + p, len - p, &vl);
        if (n == 0)
            return -ZD_EINVAL;
        p += (size_t)n;
        if (vl > len - p)
            return -ZD_EINVAL;
        if (id == want && !found) {
            if (zquic_varint_get(tp + p, (size_t)vl, &v) != (int)vl)
                return -ZD_EINVAL;
            *val = v;
            found = 1;
        }
        p += (size_t)vl;
    }
    return found;
}

static int parse_peer_tp(struct zquic_conn *c, const uint8_t *tp, uint32_t len) {
    uint64_t v = 0;
    int r;
    r = tp_get(tp, len, 0x04, &v); /* initial_max_data */
    if (r < 0)
        return r;
    zquic_tx_credit_init(&c->conn_tx, r ? v : 0);
    r = tp_get(tp, len, 0x05, &v); /* initial_max_stream_data_bidi_local */
    if (r < 0)
        return r;
    c->peer_sd_bidi_local = r ? v : 0;
    r = tp_get(tp, len, 0x06, &v); /* initial_max_stream_data_bidi_remote */
    if (r < 0)
        return r;
    c->peer_sd_bidi_remote = r ? v : 0;
    r = tp_get(tp, len, 0x07, &v); /* initial_max_stream_data_uni */
    if (r < 0)
        return r;
    c->peer_sd_uni = r ? v : 0;
    r = tp_get(tp, len, 0x0a, &v); /* ack_delay_exponent */
    if (r < 0)
        return r;
    if (r) {
        if (v > 20)
            return -ZD_EINVAL;
        c->ack_delay_exp = v;
    }
    return 0;
}

/* ---- streams ---------------------------------------------------------- */

static struct zqc_stream *stream_find(struct zquic_conn *c, uint64_t id) {
    uint32_t i;
    for (i = 0; i < ZQC_STREAMS; ++i)
        if (c->streams[i].used && c->streams[i].id == id)
            return &c->streams[i];
    return NULL;
}

/* Creates the slot for stream id.  The send limit is the peer's initial value
 * for streams of that kind (RFC 9000 18.2). */
static struct zqc_stream *stream_create(struct zquic_conn *c, uint64_t id) {
    uint32_t i;
    struct zqc_stream *s = NULL;
    uint64_t limit;
    for (i = 0; i < ZQC_STREAMS; ++i)
        if (!c->streams[i].used) {
            s = &c->streams[i];
            break;
        }
    if (!s)
        return NULL;
    zd_memset(s, 0, sizeof(*s));
    s->id = id;
    s->used = 1;
    if (zquic_stream_is_uni(id))
        limit = zquic_stream_is_server(id) ? 0 : c->peer_sd_uni;
    else
        limit = zquic_stream_is_server(id) ? c->peer_sd_bidi_local : c->peer_sd_bidi_remote;
    zquic_tx_credit_init(&s->txc, limit);
    zquic_rx_credit_init(&s->rxc, ZQC_STREAM_RX);
    zquic_crypto_rx_init(&s->rx);
    return s;
}

/* Hull of a lost range [off, off+len) into the pending resend range. */
static void requeue_range(uint64_t *lo, uint64_t *hi, int *pending, uint64_t off, uint64_t end) {
    if (end <= off)
        return;
    if (!*pending) {
        *lo = off;
        *hi = end;
        *pending = 1;
        return;
    }
    if (off < *lo)
        *lo = off;
    if (end > *hi)
        *hi = end;
}

/* ---- handshake -------------------------------------------------------- */

static void after_tls_progress(struct zquic_conn *c) {
    int st = ztls13_state(c->tls);
    if (!c->hs_installed && st >= ZTLS13_WAIT_EE && st <= ZTLS13_WAIT_FIN) {
        if (zquic_kspace_install_hs(&c->lv[1].ks, c->tls, 1) == 0)
            c->hs_installed = 1;
    }
    if (!c->tp_parsed) {
        const uint8_t *tp = NULL;
        uint32_t tp_len = 0;
        if (ztls13_peer_quic_tp(c->tls, &tp, &tp_len) == 0) {
            if (parse_peer_tp(c, tp, tp_len) != 0) {
                close_conn(c, ZQC_ERR_TRANSPORT_PARAM);
                return;
            }
            c->tp_parsed = 1;
        }
    }
    if (st == ZTLS13_CONNECTED && !c->app_installed) {
        if (zquic_kspace_install_app(&c->lv[2].ks, c->tls, 1) == 0) {
            c->app_installed = 1;
            c->state = ZQC_ESTABLISHED;
        }
    }
}

static void pump_crypto(struct zquic_conn *c, int lvl) {
    size_t fin_len = 0;
    int r = zquic_crypto_pump(&c->crx[lvl], c->tls, c->scratch, sizeof(c->scratch), c->fin,
                              sizeof(c->fin), &fin_len);
    if (r != 0) {
        close_conn(c, ZQC_ERR_PROTOCOL);
        return;
    }
    if (fin_len) {
        c->fin_len = fin_len;
        c->co[1].buf = c->fin;
        c->co[1].len = fin_len;
        c->co[1].next = 0;
    }
    after_tls_progress(c);
}

/* ---- start ------------------------------------------------------------ */

int zqc_start(struct zquic_conn *c, struct ztls13_conn *tls, const uint8_t *dcid, size_t dcid_len,
              const uint8_t *scid, size_t scid_len, const uint8_t *tp, uint32_t tp_len) {
    int n, i, r;
    if (!c || !tls || !dcid || dcid_len == 0 || dcid_len > ZQUIC_CID_MAX || !scid ||
        scid_len > ZQUIC_CID_MAX || (!tp && tp_len))
        return -ZD_EINVAL;
    zd_memset(c, 0, sizeof(*c));
    c->tls = tls;
    zd_memcpy(c->dcid, dcid, dcid_len);
    c->dcid_len = dcid_len;
    zd_memcpy(c->scid, scid, scid_len);
    c->scid_len = scid_len;
    c->ack_delay_exp = 3;
    for (i = 0; i < 3; ++i) {
        zquic_kspace_init(&c->lv[i].ks);
        zquic_space_init(&c->lv[i].loss);
        zquic_ack_init(&c->lv[i].ack);
    }
    zquic_rtt_init(&c->rtt);
    zquic_cc_init(&c->cc);
    zquic_crypto_rx_init(&c->crx[0]);
    zquic_crypto_rx_init(&c->crx[1]);
    zquic_tx_credit_init(&c->conn_tx, 0);
    zquic_rx_credit_init(&c->conn_rx, ZQC_CONN_WINDOW);

    r = ztls13_enable_quic(tls);
    if (r != 0)
        return r;
    r = ztls13_set_quic_tp(tls, tp, tp_len);
    if (r != 0)
        return r;
    n = ztls13_client_hello(tls, c->scratch, sizeof(c->scratch));
    if (n <= 5 || (size_t)(n - 5) > ZQC_CH_MAX)
        return n < 0 ? n : -ZD_EOVERFLOW;
    zd_memcpy(c->ch, c->scratch + 5, (size_t)(n - 5));
    c->ch_len = (size_t)(n - 5);
    c->co[0].buf = c->ch;
    c->co[0].len = c->ch_len;

    r = zquic_kspace_install_initial(&c->lv[0].ks, dcid, dcid_len, 1);
    if (r != 0)
        return r;
    c->state = ZQC_HANDSHAKE;
    return 0;
}

/* ---- receive ---------------------------------------------------------- */

/* Frame dispatch for one decrypted frame.  Returns 0, or a transport error
 * code to close with (returned as a positive value, 0 means ok). */
static uint64_t on_frame(struct zquic_conn *c, int lvl, uint64_t now_us, const struct zquic_frame *f,
                         int *ack_seen) {
    if (lvl < 2 && !allowed_before_app(f->type))
        return ZQC_ERR_PROTOCOL;
    switch (f->type) {
    case ZQF_PADDING:
    case ZQF_PING:
        return 0;
    case ZQF_ACK:
    case ZQF_ACK_ECN: {
        struct zquic_ack_outcome out;
        struct zqc_level *L = &c->lv[lvl];
        uint64_t largest_sent = 0;
        uint32_t i;
        if (zquic_space_on_ack(&L->loss, f, now_us, (uint32_t)c->ack_delay_exp, &c->rtt, &out) != 0)
            return ZQC_ERR_PROTOCOL;
        for (i = 0; i < ZQUIC_INFLIGHT_MAX; ++i)
            if (L->sent[i].used && L->sent[i].pn == L->loss.largest_acked)
                largest_sent = L->sent[i].sent_us;
        zquic_cc_on_ack(&c->cc, out.acked_bytes, largest_sent);
        c->pto_count = 0;
        *ack_seen = 1;
        return 0;
    }
    case ZQF_CRYPTO: {
        if (lvl >= 2)
            return ZQC_ERR_PROTOCOL;
        if (zquic_crypto_rx_insert(&c->crx[lvl], f->u.crypto.offset, f->u.crypto.data, f->u.crypto.len) != 0)
            return ZQC_ERR_CRYPTO_BUFFER;
        return 0;
    }
    case ZQF_STREAM: {
        struct zqc_stream *s;
        uint64_t end = f->u.stream.offset + (uint64_t)f->u.stream.len;
        uint64_t old, delta;
        if (lvl != 2)
            return ZQC_ERR_PROTOCOL;
        /* the client never receives streams it opened (RFC 9000 3.2) */
        if (!zquic_stream_is_server(f->u.stream.stream))
            return ZQC_ERR_STREAM_STATE;
        s = stream_find(c, f->u.stream.stream);
        if (!s) {
            s = stream_create(c, f->u.stream.stream);
            if (!s)
                return ZQC_ERR_FLOW;
        }
        if (s->rx_fin && (end > s->rx_final || (f->u.stream.fin && end != s->rx_final)))
            return ZQC_ERR_FINAL_SIZE;
        if (f->u.stream.fin && end < s->rxc.highest)
            return ZQC_ERR_FINAL_SIZE;
        old = s->rxc.highest;
        if (zquic_rx_on_data(&s->rxc, end) != 0)
            return ZQC_ERR_FLOW;
        delta = end > old ? end - old : 0;
        if (delta) {
            if (zquic_rx_on_data(&c->conn_rx, c->conn_rx.highest + delta) != 0)
                return ZQC_ERR_FLOW;
            c->conn_rx.highest += delta;
        }
        if (zquic_crypto_rx_insert(&s->rx, f->u.stream.offset, f->u.stream.data, f->u.stream.len) != 0)
            return ZQC_ERR_FLOW;
        if (f->u.stream.fin) {
            s->rx_fin = 1;
            s->rx_final = end;
        }
        return 0;
    }
    case ZQF_MAX_DATA:
        if (lvl != 2)
            return ZQC_ERR_PROTOCOL;
        zquic_tx_raise(&c->conn_tx, f->u.max_data.value);
        return 0;
    case ZQF_MAX_STREAM_DATA: {
        struct zqc_stream *s;
        if (lvl != 2)
            return ZQC_ERR_PROTOCOL;
        s = stream_find(c, f->u.max_stream_data.stream);
        if (s)
            zquic_tx_raise(&s->txc, f->u.max_stream_data.value);
        return 0;
    }
    case ZQF_HANDSHAKE_DONE:
        if (lvl != 2)
            return ZQC_ERR_PROTOCOL;
        c->hs_done = 1;
        /* RFC 9001 4.9.2: Handshake keys go once the handshake is confirmed */
        zquic_kspace_discard(&c->lv[1].ks);
        return 0;
    case ZQF_CONNECTION_CLOSE_TRANSPORT:
    case ZQF_CONNECTION_CLOSE_APP:
        c->state = ZQC_CLOSED;
        c->close_error = f->u.close.error;
        c->close_pending_error = 0;
        c->lv[lvl].ack_pending = 0;
        return 0;
    default:
        /* MAX_STREAMS, DATA_BLOCKED, NEW_CONNECTION_ID, PATH_*, RESET/STOP and
         * the rest are accepted and ignored (see the header) */
        return 0;
    }
}

static void loss_sweep(struct zquic_conn *c, int lvl, uint64_t now_us) {
    struct zqc_level *L = &c->lv[lvl];
    uint64_t lost[ZQUIC_INFLIGHT_MAX];
    uint32_t n_lost = 0, i, j;
    if (zquic_space_detect_loss(&L->loss, now_us, &c->rtt, lost, ZQUIC_INFLIGHT_MAX, &n_lost) != 0)
        return;
    uint64_t lost_bytes = 0, first_lost = 0, last_lost = 0;
    int any_lost = 0;
    for (i = 0; i < ZQUIC_INFLIGHT_MAX; ++i) {
        struct zqc_sent *e = &L->sent[i];
        int is_lost = 0, in_flight = 0;
        if (!e->used)
            continue;
        for (j = 0; j < n_lost; ++j)
            if (lost[j] == e->pn)
                is_lost = 1;
        for (j = 0; j < L->loss.count; ++j)
            if (L->loss.sent[j].pn == e->pn)
                in_flight = 1;
        if (!is_lost && in_flight)
            continue;
        if (is_lost) {
            if (!any_lost || e->sent_us < first_lost)
                first_lost = e->sent_us;
            if (!any_lost || e->sent_us > last_lost)
                last_lost = e->sent_us;
            any_lost = 1;
            lost_bytes += e->bytes;
            if (e->has_crypto && lvl < 2) {
                struct zqc_cout *co = &c->co[lvl];
                requeue_range(&co->lo, &co->hi, &co->lost, e->c_off, e->c_off + e->c_len);
            }
            if (e->has_stream) {
                struct zqc_stream *s = stream_find(c, e->sd_id);
                if (s) {
                    requeue_range(&s->lost_lo, &s->lost_hi, &s->tx_lost, e->s_off, e->s_off + e->s_len);
                    if (e->s_fin)
                        s->fin_pending = 1;
                }
            }
            if (e->has_max_data)
                c->conn_upd_pending = 1;
            if (e->has_max_sd) {
                struct zqc_stream *s = stream_find(c, e->sd_id);
                if (s)
                    s->upd_pending = 1;
            }
        }
        e->used = 0;
    }
    if (any_lost) {
        zquic_cc_on_loss(&c->cc, lost_bytes, last_lost, now_us);
        /* per-sweep approximation of RFC 9002 7.6.2: span of this sweep's losses */
        if (zquic_persistent_congestion(&c->rtt, first_lost, last_lost,
                                        lvl == 2 ? ZQC_MAX_ACK_DELAY_US : 0))
            zquic_cc_on_persistent(&c->cc);
    }
}

uint64_t zqc_timeout(const struct zquic_conn *c) {
    uint64_t best = 0;
    int lvl;
    if (c->state == ZQC_CLOSED)
        return 0;
    for (lvl = 0; lvl < 3; ++lvl) {
        const struct zqc_level *L = &c->lv[lvl];
        uint64_t last = 0, d;
        int have = 0, i;
        if (!L->ks.have_keys)
            continue;
        for (i = 0; i < (int)ZQUIC_INFLIGHT_MAX; ++i)
            if (L->sent[i].used && L->sent[i].eliciting && (!have || L->sent[i].sent_us > last)) {
                last = L->sent[i].sent_us;
                have = 1;
            }
        if (!have)
            continue;
        d = zquic_pto_deadline(&c->rtt, last, lvl == 2 ? ZQC_MAX_ACK_DELAY_US : 0, c->pto_count);
        if (best == 0 || d < best)
            best = d;
    }
    return best;
}

int zqc_on_timeout(struct zquic_conn *c, uint64_t now_us) {
    uint64_t d = zqc_timeout(c);
    int lvl;
    if (d == 0 || now_us < d)
        return 0;
    c->pto_count++;
    c->probe_pending = 1;
    c->probe_lvl = 0;
    for (lvl = 2; lvl >= 0; --lvl)
        if (c->lv[lvl].ks.have_keys && lvl_ready(c, lvl)) {
            c->probe_lvl = lvl;
            break;
        }
    return 1;
}

static int process_packet(struct zquic_conn *c, int lvl, uint64_t now_us, uint8_t *pkt, size_t pkt_len,
                          size_t pn_off, int learn_scid) {
    struct zqc_level *L = &c->lv[lvl];
    uint8_t pt[ZQC_DGRAM_MAX];
    size_t pt_len = 0, pos = 0;
    uint64_t pn = 0;
    int elic = 0, ack_seen = 0, r;
    uint64_t err = 0;
    if (!lvl_ready(c, lvl))
        return 0; /* keys not yet available or discarded: drop */
    r = zquic_kspace_open(&L->ks, pkt, pkt_len, pn_off, &pn, pt, sizeof(pt), &pt_len);
    if (r != 0)
        return 0; /* duplicate, too old, or failed authentication: drop */
    if (learn_scid && !c->server_cid_known) {
        /* the server's Source CID becomes our Destination CID (RFC 9000 7.2) */
        size_t dl = pkt[5], p = 6 + dl;
        if (p < pkt_len && pkt[p] <= ZQUIC_CID_MAX && p + 1 + pkt[p] <= pkt_len) {
            c->dcid_len = pkt[p];
            zd_memcpy(c->dcid, pkt + p + 1, c->dcid_len);
            c->server_cid_known = 1;
        }
    }
    while (pos < pt_len) {
        struct zquic_frame f;
        int n = zquic_frame_parse(pt + pos, pt_len - pos, &f);
        if (n <= 0) {
            close_conn(c, ZQC_ERR_FRAME_ENCODING);
            return 0;
        }
        pos += (size_t)n;
        if (ack_eliciting(f.type))
            elic = 1;
        err = on_frame(c, lvl, now_us, &f, &ack_seen);
        if (err) {
            close_conn(c, err);
            return 0;
        }
        if (c->state == ZQC_CLOSED)
            return 0;
    }
    zquic_ack_record(&L->ack, pn, elic);
    if (elic)
        L->ack_pending = 1;
    if (ack_seen)
        loss_sweep(c, lvl, now_us);
    if (lvl < 2 && zquic_crypto_rx_ready(&c->crx[lvl]) > 0)
        pump_crypto(c, lvl);
    return 0;
}

int zqc_recv(struct zquic_conn *c, uint64_t now_us, uint8_t *buf, size_t len) {
    if (!c || (!buf && len))
        return -ZD_EINVAL;
    while (len > 0 && c->state != ZQC_CLOSED) {
        size_t pkt_len = 0, pn_off = 0;
        int lvl;
        if (buf[0] & 0x80) {
            uint8_t type = 0;
            int r = zquic_parse_long(buf, len, &type, &pn_off, &pkt_len);
            if (r != 1)
                return -ZD_EINVAL; /* truncated or malformed: drop the rest */
            if (type == 1) { /* 0-RTT: not used by this client */
                buf += pkt_len;
                len -= pkt_len;
                continue;
            }
            lvl = type == 0 ? 0 : 1;
            process_packet(c, lvl, now_us, buf, pkt_len, pn_off, lvl == 0);
        } else {
            pn_off = 1 + c->scid_len;
            pkt_len = len;
            if (len < pn_off + 4 + ZQUIC_TAG_LEN)
                return -ZD_EINVAL;
            process_packet(c, 2, now_us, buf, pkt_len, pn_off, 0);
        }
        buf += pkt_len;
        len -= pkt_len;
    }
    return 0;
}

/* ---- send ------------------------------------------------------------- */

/* Writes a long or short header for lvl into hdr; returns its length. */
/* body_len is pn_len + payload length: the bytes the Length field covers,
 * minus the AEAD tag, which is added here. */
static size_t header_put(const struct zquic_conn *c, int lvl, size_t body_len, uint8_t *hdr,
                         size_t cap) {
    size_t p = 0;
    if (lvl == 2) {
        hdr[p++] = 0x40;
        zd_memcpy(hdr + p, c->dcid, c->dcid_len);
        p += c->dcid_len;
        return p;
    }
    hdr[p++] = (uint8_t)(0xc0 | ((lvl == 1 ? 2u : 0u) << 4));
    hdr[p++] = 0x00;
    hdr[p++] = 0x00;
    hdr[p++] = 0x00;
    hdr[p++] = 0x01; /* version 1 */
    hdr[p++] = (uint8_t)c->dcid_len;
    zd_memcpy(hdr + p, c->dcid, c->dcid_len);
    p += c->dcid_len;
    hdr[p++] = (uint8_t)c->scid_len;
    zd_memcpy(hdr + p, c->scid, c->scid_len);
    p += c->scid_len;
    if (lvl == 0)
        hdr[p++] = 0x00; /* empty token */
    {
        int vs = zquic_varint_put(hdr + p, cap - p, (uint64_t)(body_len + ZQUIC_TAG_LEN));
        if (vs > 0)
            p += (size_t)vs;
    }
    return p;
}

static size_t header_size(const struct zquic_conn *c, int lvl, size_t body_len) {
    uint8_t tmp[96];
    return header_put(c, lvl, body_len, tmp, sizeof(tmp));
}

struct send_plan {
    int has_ack;
    int ping;       /* PING probe after a PTO */
    int lvl;
    int crypto;     /* CRYPTO frame from co[lvl] */
    int crypto_retx;
    uint64_t c_off, c_len;
    int stream;     /* STREAM frame */
    int stream_idx;
    int stream_retx;
    uint64_t s_off, s_len;
    int s_fin;
    int max_data;
    int max_sd;
    int max_sd_idx;
    uint64_t max_sd_limit;
};

/* Chooses the next STREAM frame (app level only).  Retransmissions first, then
 * new data within flow control, then a bare FIN. */
static void plan_stream(struct zquic_conn *c, struct send_plan *p, uint64_t budget) {
    uint32_t i;
    for (i = 0; i < ZQC_STREAMS; ++i) {
        struct zqc_stream *s = &c->streams[i];
        uint64_t avail, len;
        if (!s->used)
            continue;
        if (s->tx_lost && s->lost_lo < s->lost_hi) {
            len = u64_min(u64_min(s->lost_hi - s->lost_lo, budget), ZQC_CHUNK);
            p->stream = 1;
            p->stream_idx = (int)i;
            p->stream_retx = 1;
            p->s_off = s->lost_lo;
            p->s_len = len;
            p->s_fin = s->fin_pending && s->lost_lo + len == s->tx_len;
            return;
        }
        if (s->tx_next < s->tx_len) {
            uint64_t sa = s->txc.limit > s->txc.sent ? s->txc.limit - s->txc.sent : 0;
            uint64_t ca = c->conn_tx.limit > c->conn_tx.sent ? c->conn_tx.limit - c->conn_tx.sent : 0;
            avail = u64_min(sa, ca);
            len = u64_min(u64_min(s->tx_len - s->tx_next, avail), u64_min(budget, ZQC_CHUNK));
            if (len == 0)
                continue; /* blocked by flow control */
            p->stream = 1;
            p->stream_idx = (int)i;
            p->stream_retx = 0;
            p->s_off = s->tx_next;
            p->s_len = len;
            p->s_fin = s->fin_pending && s->tx_next + len == s->tx_len;
            return;
        }
        if (s->fin_pending) {
            p->stream = 1;
            p->stream_idx = (int)i;
            p->stream_retx = 0;
            p->s_off = s->tx_len;
            p->s_len = 0;
            p->s_fin = 1;
            return;
        }
    }
}

/* Builds one packet at the given level into out.  Returns the packet length,
 * 0 when there is nothing to send at this level, or a negative code.  State
 * changes are committed only after the packet is sealed. */
static int build_packet(struct zquic_conn *c, int lvl, uint64_t now_us, uint8_t *out, size_t avail,
                        size_t target_total) {
    struct zqc_level *L = &c->lv[lvl];
    struct send_plan p;
    uint8_t pl[ZQC_DGRAM_MAX];
    uint8_t hdr[96];
    size_t pl_len = 0, overhead, budget, hl, total;
    uint64_t pn = 0;
    uint32_t pn_len = 0;
    int w, r, i;
    int eliciting = 0;
    int cc_block = 0;
    struct zqc_sent *slot = NULL;

    zd_memset(&p, 0, sizeof(p));
    p.lvl = lvl;
    if (!lvl_ready(c, lvl))
        return 0;
    if (lvl == 0 && c->co[0].next >= c->co[0].len && !c->co[0].lost && !L->ack_pending &&
        !(c->probe_pending && c->probe_lvl == lvl))
        return 0;

    overhead = lvl == 2 ? 1 + c->dcid_len + 4 + ZQUIC_TAG_LEN
                        : 1 + 4 + 1 + c->dcid_len + 1 + c->scid_len + 1 + 8 + 4 + ZQUIC_TAG_LEN;
    if (avail <= overhead + 32)
        return 0;
    budget = avail - overhead - 32; /* room for frame headers */

    /* 1. ACK */
    if (L->ack_pending && L->ack.have_largest) {
        struct zquic_frame f;
        if (zquic_ack_build(&L->ack, 0, 0, 0, 0, 0, &f) == 0) {
            w = zquic_frame_write(pl + pl_len, ZQC_DGRAM_MAX - pl_len, &f);
            if (w > 0)
                pl_len += (size_t)w;
            p.has_ack = w > 0;
        }
    }
    /* 2. probe PING after a PTO (RFC 9002 6.2.4) */
    if (c->probe_pending && c->probe_lvl == lvl) {
        pl[pl_len++] = 0x01; /* PING */
        p.ping = 1;
    }

    /* 3. CRYPTO (Initial, Handshake) or STREAM / flow control (1-RTT).  New
     * data waits for congestion window room; probes and ACKs do not. */
    cc_block = !p.ping && zquic_cc_available(&c->cc) < ZQUIC_MAX_DATAGRAM;
    if (lvl < 2) {
        struct zqc_cout *co = &c->co[lvl];
        uint64_t room = budget > pl_len ? budget - pl_len : 0;
        if (cc_block) {
            /* nothing: window closed */
        } else if (co->lost && co->lo < co->hi) {
            p.crypto = 1;
            p.crypto_retx = 1;
            p.c_off = co->lo;
            p.c_len = u64_min(u64_min(co->hi - co->lo, room), ZQC_CHUNK);
        } else if (co->next < co->len) {
            p.crypto = 1;
            p.c_off = co->next;
            p.c_len = u64_min(u64_min(co->len - co->next, room), ZQC_CHUNK);
        }
        if (p.crypto) {
            struct zquic_frame f;
            zd_memset(&f, 0, sizeof(f));
            f.type = ZQF_CRYPTO;
            f.u.crypto.offset = p.c_off;
            f.u.crypto.data = co->buf + p.c_off;
            f.u.crypto.len = (size_t)p.c_len;
            w = zquic_frame_write(pl + pl_len, ZQC_DGRAM_MAX - pl_len, &f);
            if (w <= 0)
                return w < 0 ? -ZD_EOVERFLOW : 0;
            pl_len += (size_t)w;
        }
    } else {
        uint32_t k;
        if (c->conn_upd_pending) {
            struct zquic_frame f;
            zd_memset(&f, 0, sizeof(f));
            f.type = ZQF_MAX_DATA;
            f.u.max_data.value = c->conn_upd_limit;
            w = zquic_frame_write(pl + pl_len, ZQC_DGRAM_MAX - pl_len, &f);
            if (w > 0) {
                pl_len += (size_t)w;
                p.max_data = 1;
            }
        }
        for (k = 0; k < ZQC_STREAMS; ++k) {
            struct zqc_stream *s = &c->streams[k];
            if (s->used && s->upd_pending) {
                struct zquic_frame f;
                zd_memset(&f, 0, sizeof(f));
                f.type = ZQF_MAX_STREAM_DATA;
                f.u.max_stream_data.stream = s->id;
                f.u.max_stream_data.value = s->upd_limit;
                w = zquic_frame_write(pl + pl_len, ZQC_DGRAM_MAX - pl_len, &f);
                if (w > 0) {
                    pl_len += (size_t)w;
                    p.max_sd = 1;
                    p.max_sd_idx = (int)k;
                    p.max_sd_limit = s->upd_limit;
                }
                break; /* one flow-control update per packet */
            }
        }
        if (!cc_block)
            plan_stream(c, &p, budget > pl_len ? budget - pl_len : 0);
        if (p.stream) {
            struct zqc_stream *s = &c->streams[p.stream_idx];
            struct zquic_frame f;
            zd_memset(&f, 0, sizeof(f));
            f.type = ZQF_STREAM;
            f.u.stream.stream = s->id;
            f.u.stream.offset = p.s_off;
            f.u.stream.data = s->tx + p.s_off;
            f.u.stream.len = (size_t)p.s_len;
            f.u.stream.fin = p.s_fin;
            w = zquic_frame_write(pl + pl_len, ZQC_DGRAM_MAX - pl_len, &f);
            if (w <= 0)
                return w < 0 ? -ZD_EOVERFLOW : 0;
            pl_len += (size_t)w;
        }
    }
    if (pl_len == 0)
        return 0;

    /* 3. packet number, then padding: the Initial datagram minimum, and the
     * 4-byte header-protection sample rule */
    r = zquic_kspace_next_pn(&L->ks, &pn, &pn_len);
    if (r != 0)
        return r;
    if (lvl == 0 && target_total) {
        size_t tot = header_size(c, lvl, pn_len + pl_len) + pn_len + pl_len + ZQUIC_TAG_LEN;
        if (tot < target_total) {
            size_t pad = target_total - tot;
            if (pl_len + pad > ZQC_DGRAM_MAX - 64)
                return -ZD_EOVERFLOW;
            zd_memset(pl + pl_len, 0, pad);
            pl_len += pad;
        }
    }
    if (pn_len + pl_len < 4) {
        size_t need = 4 - pn_len - pl_len;
        zd_memset(pl + pl_len, 0, need);
        pl_len += need;
    }
    hl = header_put(c, lvl, pn_len + pl_len, hdr, sizeof(hdr));
    if (hl == 0 || hl + pn_len + pl_len + ZQUIC_TAG_LEN > avail)
        return 0; /* does not fit this datagram: send it in the next one */

    {
        int sealed = zquic_kspace_seal(&L->ks, hdr, hl, pn, pn_len, pl, pl_len, out, avail);
        if (sealed < 0)
            return sealed;
        total = (size_t)sealed;
    }

    /* the loss tracker must number packets the same way */
    {
        uint64_t lpn = 0;
        eliciting = p.stream || p.crypto || p.max_data || p.max_sd || p.ping;
        if (zquic_space_on_sent(&L->loss, now_us, (uint32_t)total, eliciting, &lpn) != 0 || lpn != pn)
            return -ZD_EINVAL;
        zquic_cc_on_sent(&c->cc, total);
    }
    for (i = 0; i < (int)ZQUIC_INFLIGHT_MAX; ++i)
        if (!L->sent[i].used) {
            slot = &L->sent[i];
            break;
        }
    if (!slot)
        return -ZD_EOVERFLOW;
    zd_memset(slot, 0, sizeof(*slot));
    slot->used = 1;
    slot->pn = pn;
    slot->eliciting = (uint8_t)eliciting;
    slot->bytes = (uint32_t)total;
    slot->sent_us = now_us;
    if (p.ping) {
        c->probe_pending = 0;
    }
    if (p.crypto) {
        slot->has_crypto = 1;
        slot->c_off = p.c_off;
        slot->c_len = (uint32_t)p.c_len;
        /* commit */
        {
            struct zqc_cout *co = &c->co[lvl];
            if (p.crypto_retx) {
                uint64_t e = p.c_off + p.c_len;
                if (e >= co->hi)
                    co->lost = 0;
                else
                    co->lo = e;
            } else {
                co->next = p.c_off + p.c_len;
            }
        }
    }
    if (p.stream) {
        struct zqc_stream *s = &c->streams[p.stream_idx];
        slot->has_stream = 1;
        slot->sd_id = s->id;
        slot->s_off = p.s_off;
        slot->s_len = (uint32_t)p.s_len;
        slot->s_fin = (uint8_t)p.s_fin;
        if (p.stream_retx) {
            uint64_t e = p.s_off + p.s_len;
            if (e >= s->lost_hi)
                s->tx_lost = 0;
            else
                s->lost_lo = e;
        } else if (p.s_len) {
            s->tx_next = p.s_off + p.s_len;
            zquic_tx_consume(&s->txc, p.s_len);
            zquic_tx_consume(&c->conn_tx, p.s_len);
        }
        if (p.s_fin)
            s->fin_pending = 0;
    }
    if (p.max_data) {
        slot->has_max_data = 1;
        c->conn_upd_pending = 0;
    }
    if (p.max_sd) {
        slot->has_max_sd = 1;
        slot->sd_id = c->streams[p.max_sd_idx].id;
        c->streams[p.max_sd_idx].upd_pending = 0;
    }
    if (p.has_ack)
        L->ack_pending = 0;
    if (lvl == 1 && c->lv[0].ks.have_keys)
        zquic_kspace_discard(&c->lv[0].ks); /* RFC 9001 4.9.1 */
    return (int)total;
}

int zqc_send(struct zquic_conn *c, uint64_t now_us, uint8_t *out, size_t cap, size_t *n) {
    size_t used = 0;
    int lvl;
    if (!c || !out || !n)
        return -ZD_EINVAL;
    *n = 0;
    if (c->state == ZQC_CLOSED || cap < ZQC_DGRAM_MAX)
        return 0;
    for (lvl = 0; lvl < 3; ++lvl) {
        size_t avail = ZQC_DGRAM_MAX - used;
        size_t target = 0;
        int w;
        if (lvl == 0 && used == 0)
            target = ZQC_INITIAL_MIN;
        w = build_packet(c, lvl, now_us, out + used, avail, target);
        if (w < 0)
            return w;
        used += (size_t)w;
        if (used >= ZQC_DGRAM_MAX)
            break;
    }
    *n = used;
    return 0;
}

/* ---- stream API ------------------------------------------------------- */

int zqc_stream_write(struct zquic_conn *c, uint64_t id, const uint8_t *data, size_t len, int fin) {
    struct zqc_stream *s;
    size_t room, n;
    if (!c || (!data && len) || id > ZQUIC_STREAM_ID_MAX)
        return -ZD_EINVAL;
    if (zquic_stream_is_server(id))
        return -ZD_EINVAL;
    if (c->state != ZQC_ESTABLISHED)
        return -ZD_ESTATE;
    s = stream_find(c, id);
    if (!s) {
        s = stream_create(c, id);
        if (!s)
            return -ZD_ENOSPC;
    }
    if (s->fin_wanted)
        return -ZD_ESTATE;
    room = ZQC_STREAM_TX - (size_t)s->tx_len;
    n = len < room ? len : room;
    if (n) {
        zd_memcpy(s->tx + s->tx_len, data, n);
        s->tx_len += n;
    }
    if (fin && n == len) {
        s->fin_wanted = 1;
        s->fin_pending = 1;
    }
    return (int)n;
}

int zqc_stream_read(struct zquic_conn *c, uint64_t id, uint8_t *out, size_t cap, size_t *n, int *fin) {
    struct zqc_stream *s;
    size_t got = 0;
    uint64_t newlim = 0;
    if (!c || !out || !n || !fin)
        return -ZD_EINVAL;
    *n = 0;
    *fin = 0;
    s = stream_find(c, id);
    if (!s)
        return -ZD_ENOENT;
    if (zquic_crypto_rx_read(&s->rx, out, cap, &got) != 0)
        return -ZD_EINVAL;
    *n = got;
    if (got) {
        if (zquic_rx_on_read(&s->rxc, s->rx.delivered, &newlim)) {
            s->upd_pending = 1;
            s->upd_limit = newlim;
        }
        c->conn_read += got;
        if (zquic_rx_on_read(&c->conn_rx, c->conn_read, &newlim)) {
            c->conn_upd_pending = 1;
            c->conn_upd_limit = newlim;
        }
    }
    if (s->rx_fin && s->rx.delivered == s->rx_final)
        *fin = 1;
    return 0;
}

enum zqc_state zqc_state(const struct zquic_conn *c) {
    return c->state;
}

int zqc_closed_by_peer(const struct zquic_conn *c, uint64_t *code) {
    if (!c || c->state != ZQC_CLOSED || c->close_pending_error)
        return 0;
    if (code)
        *code = c->close_error;
    return 1;
}
