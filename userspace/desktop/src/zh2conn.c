/* HTTP/2 client connection state machine.  See zh2conn.h. */

#include <zeroos/desktop/zh2conn.h>

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static uint32_t get32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

/* Appends one frame at pos.  Returns the new position, or -ZD_EOVERFLOW. */
static int emit(uint8_t *out, uint32_t cap, uint32_t pos, uint8_t type, uint8_t flags, uint32_t stream,
                const uint8_t *payload, uint32_t len) {
    if (pos > cap || cap - pos < 9 || cap - pos - 9 < len)
        return -ZD_EOVERFLOW;
    if (zhttp2_write_frame_header(out + pos, len, type, flags, stream) != 0)
        return -ZD_EINVAL;
    if (len)
        zd_memcpy(out + pos + 9, payload, len);
    return (int)(pos + 9 + len);
}

static struct zh2c_stream *find_stream(struct zh2c_conn *c, uint32_t id) {
    uint32_t i;
    if (id == 0)
        return NULL;
    for (i = 0; i < ZH2C_MAX_STREAMS; ++i)
        if (c->streams[i].id == id)
            return &c->streams[i];
    return NULL;
}

static int is_open(uint8_t s) { return s == ZH2C_S_OPEN || s == ZH2C_S_HALF_LOCAL || s == ZH2C_S_HALF_REMOTE; }

static uint32_t open_count(const struct zh2c_conn *c) {
    uint32_t i, n = 0;
    for (i = 0; i < ZH2C_MAX_STREAMS; ++i)
        if (c->streams[i].id != 0 && is_open(c->streams[i].state))
            ++n;
    return n;
}

static struct zh2c_stream *free_slot(struct zh2c_conn *c) {
    uint32_t i;
    for (i = 0; i < ZH2C_MAX_STREAMS; ++i)
        if (c->streams[i].id == 0)
            return &c->streams[i];
    for (i = 0; i < ZH2C_MAX_STREAMS; ++i)
        if (c->streams[i].state == ZH2C_S_CLOSED) {
            zd_memset(&c->streams[i], 0, sizeof(c->streams[i]));
            return &c->streams[i];
        }
    return NULL;
}

/* Connection error: GOAWAY into out (when it fits), state FAILED. */
static int fatal(struct zh2c_conn *c, uint8_t *out, uint32_t cap, uint32_t *out_len, uint32_t code, int rc) {
    uint8_t body[8];
    int n;
    put32(body, 0); /* last-stream-id: we accept no peer-initiated streams */
    put32(body + 4, code);
    n = emit(out, cap, 0, ZHTTP2_T_GOAWAY, 0, 0, body, 8);
    *out_len = n > 0 ? (uint32_t)n : 0;
    c->state = ZH2C_FAILED;
    c->err = code;
    return rc;
}

int zh2c_init(struct zh2c_conn *c) {
    if (!c)
        return -ZD_EINVAL;
    zd_memset(c, 0, sizeof(*c));
    zhttp2_settings_default(&c->peer);
    c->local.header_table_size = 4096;
    c->local.enable_push = 0;
    c->local.max_concurrent = ZH2C_MAX_STREAMS;
    c->local.initial_window = 65535;
    c->local.max_frame = ZHTTP2_DEFAULT_MAX_FRAME;
    c->local.max_header_list = ZH2C_HDR_MAX;
    c->conn_send.value = 65535;
    c->conn_recv.value = 65535;
    c->next_id = 1;
    zhpack_dec_init(&c->dec, c->local.header_table_size);
    c->state = ZH2C_NEW;
    return 0;
}

int zh2c_state(const struct zh2c_conn *c) { return c ? c->state : ZH2C_FAILED; }

int zh2c_start(struct zh2c_conn *c, uint8_t *out, uint32_t cap, uint32_t *out_len) {
    static const uint16_t ids[4] = {ZHTTP2_S_HEADER_TABLE_SIZE, ZHTTP2_S_ENABLE_PUSH, ZHTTP2_S_INITIAL_WINDOW,
                                    ZHTTP2_S_MAX_HEADER_LIST};
    uint32_t vals[4];
    uint8_t set[24];
    uint32_t i;
    int n;
    if (!c || !out || !out_len)
        return -ZD_EINVAL;
    if (c->state != ZH2C_NEW)
        return -ZD_ESTATE;
    if (cap < ZH2C_OUT_MIN)
        return -ZD_EOVERFLOW;
    vals[0] = c->local.header_table_size;
    vals[1] = c->local.enable_push;
    vals[2] = c->local.initial_window;
    vals[3] = c->local.max_header_list;
    for (i = 0; i < 4; ++i) {
        set[i * 6] = (uint8_t)(ids[i] >> 8);
        set[i * 6 + 1] = (uint8_t)ids[i];
        put32(set + i * 6 + 2, vals[i]);
    }
    zd_memcpy(out, zhttp2_preface, ZHTTP2_PREFACE_LEN);
    n = emit(out, cap, ZHTTP2_PREFACE_LEN, ZHTTP2_T_SETTINGS, 0, 0, set, 24);
    if (n < 0)
        return n;
    c->state = ZH2C_READY;
    *out_len = (uint32_t)n;
    return 0;
}

/* Encodes the request header list into c->enc (literal representations). */
static int encode_block(struct zh2c_conn *c, const struct zh2c_hdr *hdrs, uint32_t n, uint32_t *len) {
    uint32_t i, used = 0;
    for (i = 0; i < n; ++i) {
        int w = zhpack_encode_literal(c->enc + used, ZH2C_HDR_MAX - used, hdrs[i].name, hdrs[i].name_len,
                                      hdrs[i].value, hdrs[i].value_len);
        if (w < 0)
            return w;
        used += (uint32_t)w;
    }
    *len = used;
    return 0;
}

int zh2c_open_request(struct zh2c_conn *c, const struct zh2c_hdr *hdrs, uint32_t n, int end_stream, uint8_t *out,
                      uint32_t cap, uint32_t *out_len, uint32_t *stream) {
    struct zh2c_stream *s;
    uint32_t blen, pos = 0, off = 0, chunk, max_frame;
    uint8_t flags;
    int w;
    if (!c || (!hdrs && n) || !out || !out_len || !stream)
        return -ZD_EINVAL;
    if (c->state != ZH2C_READY)
        return -ZD_ESTATE; /* not started, failed, or draining (GOAWAY) */
    if (n == 0 || cap < ZH2C_OUT_MIN)
        return n == 0 ? -ZD_EINVAL : -ZD_EOVERFLOW;
    if (c->next_id > 0x7ffffffeu)
        return -ZD_EPERM; /* stream ids exhausted */
    if (open_count(c) >= c->peer.max_concurrent)
        return -ZD_EPERM; /* SETTINGS_MAX_CONCURRENT_STREAMS */
    s = free_slot(c);
    if (!s)
        return -ZD_EPERM; /* local table full */
    w = encode_block(c, hdrs, n, &blen);
    if (w != 0)
        return w;
    max_frame = c->peer.max_frame;
    flags = end_stream ? ZHTTP2_F_END_STREAM : 0;
    chunk = blen < max_frame ? blen : max_frame;
    if (chunk == blen)
        flags |= ZHTTP2_F_END_HEADERS;
    w = emit(out, cap, 0, ZHTTP2_T_HEADERS, flags, c->next_id, c->enc, chunk);
    if (w < 0)
        return w;
    pos = (uint32_t)w;
    off = chunk;
    while (off < blen) {
        uint32_t left = blen - off;
        uint8_t cflags = 0;
        chunk = left < max_frame ? left : max_frame;
        if (chunk == left)
            cflags = ZHTTP2_F_END_HEADERS;
        w = emit(out, cap, pos, ZHTTP2_T_CONTINUATION, cflags, c->next_id, c->enc + off, chunk);
        if (w < 0)
            return w;
        pos = (uint32_t)w;
        off += chunk;
    }
    s->id = c->next_id;
    s->state = end_stream ? ZH2C_S_HALF_LOCAL : ZH2C_S_OPEN;
    s->send_win = c->peer.initial_window;
    s->recv_win = c->local.initial_window;
    *stream = c->next_id;
    c->next_id += 2;
    *out_len = pos;
    return 0;
}

int zh2c_send_data(struct zh2c_conn *c, uint32_t stream, const uint8_t *data, uint32_t len, int end_stream,
                   uint8_t *out, uint32_t cap, uint32_t *consumed, uint32_t *out_len) {
    struct zh2c_stream *s;
    uint32_t pos = 0, done = 0;
    if (!c || (!data && len) || !out || !consumed || !out_len)
        return -ZD_EINVAL;
    *consumed = 0;
    *out_len = 0;
    if (c->state != ZH2C_READY && c->state != ZH2C_GOAWAY_RECV)
        return -ZD_ESTATE;
    s = find_stream(c, stream);
    if (!s || !(s->state == ZH2C_S_OPEN || s->state == ZH2C_S_HALF_REMOTE))
        return -ZD_ENOENT; /* not sendable: unknown, or we already ended it */
    if (len == 0 && !end_stream)
        return 0;
    /* each DATA frame: at most peer max frame, at most the open windows */
    while (done < len) {
        int64_t avail = c->conn_send.value < s->send_win ? c->conn_send.value : s->send_win;
        uint32_t left = len - done, chunk = left;
        uint8_t flags = 0;
        int w;
        if (avail <= 0)
            break; /* wait for WINDOW_UPDATE and retry with the rest */
        if (chunk > c->peer.max_frame)
            chunk = c->peer.max_frame;
        if (avail < (int64_t)chunk)
            chunk = (uint32_t)avail;
        if (chunk == left && end_stream)
            flags |= ZHTTP2_F_END_STREAM;
        w = emit(out, cap, pos, ZHTTP2_T_DATA, flags, stream, data + done, chunk);
        if (w < 0)
            break; /* out of room: caller retries with the rest */
        pos = (uint32_t)w;
        done += chunk;
        c->conn_send.value -= chunk;
        s->send_win -= chunk;
    }
    if (done == len && end_stream) {
        /* the last DATA frame above carried END_STREAM unless the body was empty */
        if (len == 0) {
            int w = emit(out, cap, pos, ZHTTP2_T_DATA, ZHTTP2_F_END_STREAM, stream, NULL, 0);
            if (w < 0)
                return w;
            pos = (uint32_t)w;
        }
        s->state = s->state == ZH2C_S_HALF_REMOTE ? ZH2C_S_CLOSED : ZH2C_S_HALF_LOCAL;
    }
    *consumed = done;
    *out_len = pos;
    return 0;
}

int zh2c_release(struct zh2c_conn *c, uint32_t stream, uint32_t n, uint8_t *out, uint32_t cap, uint32_t *out_len) {
    uint8_t inc[4];
    uint32_t pos = 0;
    struct zh2c_stream *s;
    int w;
    if (!c || !out || !out_len)
        return -ZD_EINVAL;
    *out_len = 0;
    if (c->state == ZH2C_FAILED || c->state == ZH2C_NEW)
        return -ZD_ESTATE;
    if (n == 0)
        return 0;
    if (n > ZHTTP2_WINDOW_MAX)
        return -ZD_EINVAL;
    if (cap < ZH2C_OUT_MIN)
        return -ZD_EOVERFLOW;
    if (c->conn_recv.value + (int64_t)n > ZHTTP2_WINDOW_MAX)
        return -ZD_EINVAL;
    c->conn_recv.value += n;
    put32(inc, n);
    w = emit(out, cap, 0, ZHTTP2_T_WINDOW_UPDATE, 0, 0, inc, 4);
    if (w < 0)
        return w;
    pos = (uint32_t)w;
    s = find_stream(c, stream);
    if (s && is_open(s->state)) {
        if (s->recv_win + (int64_t)n > ZHTTP2_WINDOW_MAX)
            return -ZD_EINVAL;
        s->recv_win += n;
        put32(inc, n);
        w = emit(out, cap, pos, ZHTTP2_T_WINDOW_UPDATE, 0, stream, inc, 4);
        if (w < 0)
            return w;
        pos = (uint32_t)w;
    }
    *out_len = pos;
    return 0;
}

/* Strips PADDED / PRIORITY prefixes.  Sets *body and *blen to the content. */
static int strip_payload(const uint8_t *p, uint32_t len, uint8_t flags, int has_priority, const uint8_t **body,
                         uint32_t *blen) {
    uint32_t pad = 0, skip = 0;
    if (flags & ZHTTP2_F_PADDED) {
        if (len < 1)
            return -ZD_EINVAL;
        pad = p[0];
        p++;
        len--;
        skip++;
    }
    if (has_priority && (flags & ZHTTP2_F_PRIORITY)) {
        if (len < 5)
            return -ZD_EINVAL;
        p += 5;
        len -= 5;
        skip += 5;
    }
    if (pad > len)
        return -ZD_EINVAL; /* padding longer than the rest */
    *body = p;
    *blen = len - pad;
    (void)skip;
    return 0;
}

/* Applies a complete, decoded header block to a stream (or discards it). */
static int finish_block(struct zh2c_conn *c, uint8_t *out, uint32_t cap, uint32_t *out_len,
                        struct zh2c_event *ev) {
    struct zh2c_stream *s;
    int w;
    uint32_t pos = 0;
    /* HPACK state must advance even for a discarded block (RFC 7541 2.2) */
    if (zhpack_decode(&c->dec, c->hblk, c->hblk_len, &c->hdrs) != 0)
        return fatal(c, out, cap, out_len, ZH2C_E_COMPRESSION, -ZD_EINVAL);
    s = find_stream(c, c->hblk_stream);
    if (!s || !(s->state == ZH2C_S_OPEN || s->state == ZH2C_S_HALF_LOCAL)) {
        /* a closed stream: reset it, the connection stays up */
        uint8_t body[4];
        put32(body, ZH2C_E_STREAM_CLOSED);
        w = emit(out, cap, 0, ZHTTP2_T_RST_STREAM, 0, c->hblk_stream, body, 4);
        *out_len = w > 0 ? (uint32_t)w : 0;
        return w < 0 ? w : 0;
    }
    ev->type = ZH2C_EV_HEADERS;
    ev->stream = c->hblk_stream;
    ev->end_stream = (uint8_t)(c->hblk_end_stream ? 1 : 0);
    ev->headers = &c->hdrs;
    if (c->hblk_end_stream)
        s->state = s->state == ZH2C_S_HALF_LOCAL ? ZH2C_S_CLOSED : ZH2C_S_HALF_REMOTE;
    (void)pos;
    *out_len = 0;
    return 0;
}

static int on_headers_or_cont_block(struct zh2c_conn *c, const struct zhttp2_frame *f, const uint8_t *frag,
                                    uint32_t flen, uint8_t *out, uint32_t cap, uint32_t *out_len,
                                    struct zh2c_event *ev) {
    if (c->hblk_len + flen > ZH2C_HDR_MAX)
        return fatal(c, out, cap, out_len, ZH2C_E_CALM, -ZD_EOVERFLOW);
    zd_memcpy(c->hblk + c->hblk_len, frag, flen);
    c->hblk_len += flen;
    if (!(f->flags & ZHTTP2_F_END_HEADERS))
        return 0;
    return finish_block(c, out, cap, out_len, ev);
}

static int on_data(struct zh2c_conn *c, const struct zhttp2_frame *f, const uint8_t *p, uint8_t *out,
                   uint32_t cap, uint32_t *out_len, struct zh2c_event *ev) {
    struct zh2c_stream *s = find_stream(c, f->stream);
    const uint8_t *body;
    uint32_t blen;
    int w;
    if (strip_payload(p, f->len, f->flags, 0, &body, &blen) != 0)
        return fatal(c, out, cap, out_len, ZH2C_E_PROTOCOL, -ZD_EINVAL);
    /* DATA counts against the connection window even for a closed stream */
    if (zhttp2_window_consume(&c->conn_recv, f->len) != 0)
        return fatal(c, out, cap, out_len, ZH2C_E_FLOW, -ZD_EPERM);
    if (!s || !(s->state == ZH2C_S_OPEN || s->state == ZH2C_S_HALF_LOCAL)) {
        uint8_t body4[4];
        if (!s && f->stream >= c->next_id)
            return fatal(c, out, cap, out_len, ZH2C_E_PROTOCOL, -ZD_EINVAL); /* idle stream */
        put32(body4, ZH2C_E_STREAM_CLOSED);
        w = emit(out, cap, 0, ZHTTP2_T_RST_STREAM, 0, f->stream, body4, 4);
        *out_len = w > 0 ? (uint32_t)w : 0;
        return w < 0 ? w : 0;
    }
    if ((int64_t)f->len > s->recv_win)
        return fatal(c, out, cap, out_len, ZH2C_E_FLOW, -ZD_EPERM);
    s->recv_win -= f->len;
    ev->type = ZH2C_EV_DATA;
    ev->stream = f->stream;
    ev->end_stream = (uint8_t)((f->flags & ZHTTP2_F_END_STREAM) ? 1 : 0);
    ev->data = body;
    ev->len = blen;
    if (f->flags & ZHTTP2_F_END_STREAM)
        s->state = s->state == ZH2C_S_HALF_LOCAL ? ZH2C_S_CLOSED : ZH2C_S_HALF_REMOTE;
    *out_len = 0;
    return 0;
}

int zh2c_input(struct zh2c_conn *c, const uint8_t *frame, uint32_t len, uint8_t *out, uint32_t cap,
               uint32_t *out_len, struct zh2c_event *ev) {
    struct zhttp2_frame f;
    const uint8_t *p;
    int r;
    if (!c || !frame || !out || !out_len || !ev)
        return -ZD_EINVAL;
    *out_len = 0;
    ev->type = ZH2C_EV_NONE;
    if (c->state == ZH2C_NEW || c->state == ZH2C_FAILED)
        return -ZD_ESTATE;
    if (cap < ZH2C_OUT_MIN)
        return -ZD_EOVERFLOW;
    r = zhttp2_parse_frame_header(frame, len, c->local.max_frame, &f);
    if (r == -ZD_EOVERFLOW)
        return fatal(c, out, cap, out_len, ZH2C_E_FRAME_SIZE, r);
    if (r != 0 || len != 9 + f.len)
        return fatal(c, out, cap, out_len, ZH2C_E_PROTOCOL, -ZD_EINVAL);
    p = frame + 9;
    /* RFC 7540 3.5: the server's first frame must be a SETTINGS */
    if (!c->got_settings && (f.type != ZHTTP2_T_SETTINGS || (f.flags & ZHTTP2_F_ACK)))
        return fatal(c, out, cap, out_len, ZH2C_E_PROTOCOL, -ZD_EINVAL);
    r = zhttp2_check_frame_rules(&f);
    if (r != 0) {
        /* wrong payload length for a fixed-size frame is FRAME_SIZE_ERROR */
        int fixed = f.type == ZHTTP2_T_RST_STREAM || f.type == ZHTTP2_T_WINDOW_UPDATE || f.type == ZHTTP2_T_PING;
        return fatal(c, out, cap, out_len, fixed ? ZH2C_E_FRAME_SIZE : ZH2C_E_PROTOCOL, -ZD_EINVAL);
    }
    if (zhttp2_cont_step(&c->cont, &f) != 0)
        return fatal(c, out, cap, out_len, ZH2C_E_PROTOCOL, -ZD_EINVAL);

    switch (f.type) {
    case ZHTTP2_T_SETTINGS: {
        uint32_t old_iw = c->peer.initial_window;
        if (f.flags & ZHTTP2_F_ACK)
            return 0;
        c->got_settings = 1;
        r = zhttp2_apply_settings(&c->peer, p, f.len);
        if (r != 0)
            return fatal(c, out, cap, out_len, r == -ZD_EPERM ? ZH2C_E_FLOW : ZH2C_E_PROTOCOL, r);
        if (c->peer.initial_window != old_iw) {
            /* RFC 7540 6.9.2: the change applies to every open stream */
            uint32_t i;
            int64_t delta = (int64_t)c->peer.initial_window - (int64_t)old_iw;
            for (i = 0; i < ZH2C_MAX_STREAMS; ++i) {
                struct zh2c_stream *s = &c->streams[i];
                if (s->id == 0 || !is_open(s->state))
                    continue;
                if (s->send_win + delta > ZHTTP2_WINDOW_MAX)
                    return fatal(c, out, cap, out_len, ZH2C_E_FLOW, -ZD_EPERM);
                s->send_win += delta;
            }
        }
        {
            int w = emit(out, cap, 0, ZHTTP2_T_SETTINGS, ZHTTP2_F_ACK, 0, NULL, 0);
            if (w < 0)
                return w;
            *out_len = (uint32_t)w;
        }
        return 0;
    }
    case ZHTTP2_T_PING: {
        int w;
        if (f.flags & ZHTTP2_F_ACK)
            return 0;
        w = emit(out, cap, 0, ZHTTP2_T_PING, ZHTTP2_F_ACK, 0, p, 8);
        if (w < 0)
            return w;
        *out_len = (uint32_t)w;
        return 0;
    }
    case ZHTTP2_T_HEADERS: {
        const uint8_t *frag;
        uint32_t flen;
        struct zh2c_stream *s;
        if ((f.stream & 1) == 0 || f.stream >= c->next_id)
            return fatal(c, out, cap, out_len, ZH2C_E_PROTOCOL, -ZD_EINVAL); /* server-initiated or idle */
        if (strip_payload(p, f.len, f.flags, 1, &frag, &flen) != 0)
            return fatal(c, out, cap, out_len, ZH2C_E_PROTOCOL, -ZD_EINVAL);
        s = find_stream(c, f.stream);
        (void)s;
        c->hblk_len = 0;
        c->hblk_stream = f.stream;
        c->hblk_end_stream = (f.flags & ZHTTP2_F_END_STREAM) ? 1 : 0;
        return on_headers_or_cont_block(c, &f, frag, flen, out, cap, out_len, ev);
    }
    case ZHTTP2_T_CONTINUATION:
        return on_headers_or_cont_block(c, &f, p, f.len, out, cap, out_len, ev);
    case ZHTTP2_T_DATA:
        return on_data(c, &f, p, out, cap, out_len, ev);
    case ZHTTP2_T_RST_STREAM: {
        struct zh2c_stream *s = find_stream(c, f.stream);
        if (!s) {
            if (f.stream >= c->next_id)
                return fatal(c, out, cap, out_len, ZH2C_E_PROTOCOL, -ZD_EINVAL);
            return 0; /* reset of a stream we already forgot */
        }
        s->state = ZH2C_S_CLOSED;
        ev->type = ZH2C_EV_RST;
        ev->stream = f.stream;
        ev->code = get32(p);
        return 0;
    }
    case ZHTTP2_T_WINDOW_UPDATE: {
        uint32_t inc = get32(p) & 0x7fffffffu;
        if (f.stream == 0) {
            r = zhttp2_window_credit(&c->conn_send, inc);
            if (r != 0)
                return fatal(c, out, cap, out_len, r == -ZD_EPERM ? ZH2C_E_FLOW : ZH2C_E_PROTOCOL, r);
        } else {
            struct zh2c_stream *s = find_stream(c, f.stream);
            if (s && is_open(s->state)) {
                if (inc == 0)
                    return fatal(c, out, cap, out_len, ZH2C_E_PROTOCOL, -ZD_EINVAL);
                if (inc > ZHTTP2_WINDOW_MAX || s->send_win + (int64_t)inc > ZHTTP2_WINDOW_MAX)
                    return fatal(c, out, cap, out_len, ZH2C_E_FLOW, -ZD_EPERM);
                s->send_win += inc;
            }
        }
        return 0;
    }
    case ZHTTP2_T_GOAWAY:
        if (c->state == ZH2C_READY)
            c->state = ZH2C_GOAWAY_RECV;
        ev->type = ZH2C_EV_GOAWAY;
        ev->stream = get32(p) & 0x7fffffffu;
        ev->code = get32(p + 4);
        return 0;
    case ZHTTP2_T_PUSH_PROMISE:
        /* ENABLE_PUSH was advertised as 0 */
        return fatal(c, out, cap, out_len, ZH2C_E_PROTOCOL, -ZD_EINVAL);
    default:
        return 0; /* PRIORITY and unknown types: ignored */
    }
}
