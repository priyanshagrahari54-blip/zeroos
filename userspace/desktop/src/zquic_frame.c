#include <zeroos/desktop/zquic_frame.h>

#define MAX_STREAMS_LIMIT (((uint64_t)1) << 60)

/* Reads a varint at buf[*off]; -1 when the buffer ends inside it. */
static int rv(const uint8_t *buf, size_t len, size_t *off, uint64_t *v) {
    int n;
    if (*off > len)
        return -1;
    n = zquic_varint_get(buf + *off, len - *off, v);
    if (n == 0)
        return -1;
    *off += (size_t)n;
    return 0;
}

static int rbytes(const uint8_t *buf, size_t len, size_t *off, uint64_t n, const uint8_t **p) {
    if (*off > len || n > len - *off)
        return -1;
    *p = buf + *off;
    *off += (size_t)n;
    return 0;
}

static int wv(uint8_t *out, size_t cap, size_t *off, uint64_t v) {
    int n;
    if (*off > cap)
        return -ZD_EOVERFLOW;
    n = zquic_varint_put(out + *off, cap - *off, v);
    if (n < 0)
        return n;
    *off += (size_t)n;
    return 0;
}

/* keeps the first error of a sequence of writes */
#define W(x) do { if (r == 0) r = (x); } while (0)

static int wbytes(uint8_t *out, size_t cap, size_t *off, const uint8_t *p, size_t n) {
    if (*off > cap || n > cap - *off)
        return -ZD_EOVERFLOW;
    if (n)
        zd_memcpy(out + *off, p, n);
    *off += n;
    return 0;
}

/* RFC 9000 19.3.1: the ranges must stay above packet number 0. */
static int ack_check(uint64_t largest, uint64_t first, uint32_t count,
                     const struct zquic_ack_range *r) {
    uint64_t cur;
    uint32_t i;
    if (first > largest)
        return -ZD_EINVAL;
    cur = largest - first;
    for (i = 0; i < count; ++i) {
        uint64_t nl;
        if (cur < r[i].gap + 2)
            return -ZD_EINVAL;
        nl = cur - r[i].gap - 2;
        if (nl < r[i].length)
            return -ZD_EINVAL;
        cur = nl - r[i].length;
    }
    return 0;
}

static int cid_check(uint64_t seq, uint64_t retire_prior, uint64_t cid_len) {
    if (cid_len < 1 || cid_len > ZQUIC_CID_MAX_FRAME)
        return -ZD_EINVAL;
    if (retire_prior > seq)
        return -ZD_EINVAL;
    return 0;
}

int zquic_frame_parse(const uint8_t *buf, size_t len, struct zquic_frame *f) {
    size_t off = 0;
    uint64_t t, n, i;
    const uint8_t *p;
    if (!buf || !f || len == 0)
        return -ZD_EINVAL;
    zd_memset(f, 0, sizeof(*f));
    if (rv(buf, len, &off, &t) != 0)
        return -ZD_EINVAL;
    f->type = t;

    if (t >= ZQF_STREAM && t <= ZQF_STREAM + 7) {
        uint64_t flags = t & 7;
        f->type = ZQF_STREAM;
        f->u.stream.fin = (int)(flags & 1);
        if (rv(buf, len, &off, &f->u.stream.stream) != 0)
            return -ZD_EINVAL;
        f->u.stream.offset = 0;
        if (flags & 4) {
            if (rv(buf, len, &off, &f->u.stream.offset) != 0)
                return -ZD_EINVAL;
        }
        if (flags & 2) {
            if (rv(buf, len, &off, &n) != 0)
                return -ZD_EINVAL;
        } else {
            n = len - off; /* runs to the end of the packet */
        }
        if (rbytes(buf, len, &off, n, &p) != 0)
            return -ZD_EINVAL;
        f->u.stream.data = p;
        f->u.stream.len = (size_t)n;
        return (int)off;
    }

    switch (t) {
    case ZQF_PADDING:
    case ZQF_PING:
    case ZQF_HANDSHAKE_DONE:
        return (int)off;
    case ZQF_ACK:
    case ZQF_ACK_ECN:
        if (rv(buf, len, &off, &f->u.ack.largest) || rv(buf, len, &off, &f->u.ack.delay) ||
            rv(buf, len, &off, &n) || rv(buf, len, &off, &f->u.ack.first_range))
            return -ZD_EINVAL;
        if (n > ZQUIC_ACK_RANGES_MAX)
            return -ZD_EOVERFLOW;
        f->u.ack.range_count = (uint32_t)n;
        for (i = 0; i < n; ++i) {
            if (rv(buf, len, &off, &f->u.ack.ranges[i].gap) || rv(buf, len, &off, &f->u.ack.ranges[i].length))
                return -ZD_EINVAL;
        }
        if (ack_check(f->u.ack.largest, f->u.ack.first_range, f->u.ack.range_count, f->u.ack.ranges) != 0)
            return -ZD_EINVAL;
        if (t == ZQF_ACK_ECN) {
            f->u.ack.has_ecn = 1;
            if (rv(buf, len, &off, &f->u.ack.ect0) || rv(buf, len, &off, &f->u.ack.ect1) ||
                rv(buf, len, &off, &f->u.ack.ecn_ce))
                return -ZD_EINVAL;
        }
        return (int)off;
    case ZQF_RESET_STREAM:
        if (rv(buf, len, &off, &f->u.reset.stream) || rv(buf, len, &off, &f->u.reset.error) ||
            rv(buf, len, &off, &f->u.reset.final_size))
            return -ZD_EINVAL;
        return (int)off;
    case ZQF_STOP_SENDING:
        if (rv(buf, len, &off, &f->u.stop.stream) || rv(buf, len, &off, &f->u.stop.error))
            return -ZD_EINVAL;
        return (int)off;
    case ZQF_CRYPTO:
        if (rv(buf, len, &off, &f->u.crypto.offset) || rv(buf, len, &off, &n))
            return -ZD_EINVAL;
        if (rbytes(buf, len, &off, n, &p) != 0)
            return -ZD_EINVAL;
        f->u.crypto.data = p;
        f->u.crypto.len = (size_t)n;
        return (int)off;
    case ZQF_NEW_TOKEN:
        if (rv(buf, len, &off, &n) || n == 0)
            return -ZD_EINVAL;
        if (rbytes(buf, len, &off, n, &p) != 0)
            return -ZD_EINVAL;
        f->u.new_token.token = p;
        f->u.new_token.len = (size_t)n;
        return (int)off;
    case ZQF_MAX_DATA:
        if (rv(buf, len, &off, &f->u.max_data.value))
            return -ZD_EINVAL;
        return (int)off;
    case ZQF_MAX_STREAM_DATA:
        if (rv(buf, len, &off, &f->u.max_stream_data.stream) || rv(buf, len, &off, &f->u.max_stream_data.value))
            return -ZD_EINVAL;
        return (int)off;
    case ZQF_MAX_STREAMS_BIDI:
    case ZQF_MAX_STREAMS_UNI:
        if (rv(buf, len, &off, &f->u.max_streams.value) || f->u.max_streams.value > MAX_STREAMS_LIMIT)
            return -ZD_EINVAL;
        f->u.max_streams.bidi = (t == ZQF_MAX_STREAMS_BIDI);
        return (int)off;
    case ZQF_DATA_BLOCKED:
        if (rv(buf, len, &off, &f->u.data_blocked.value))
            return -ZD_EINVAL;
        return (int)off;
    case ZQF_STREAM_DATA_BLOCKED:
        if (rv(buf, len, &off, &f->u.stream_data_blocked.stream) ||
            rv(buf, len, &off, &f->u.stream_data_blocked.value))
            return -ZD_EINVAL;
        return (int)off;
    case ZQF_STREAMS_BLOCKED_BIDI:
    case ZQF_STREAMS_BLOCKED_UNI:
        if (rv(buf, len, &off, &f->u.streams_blocked.value) || f->u.streams_blocked.value > MAX_STREAMS_LIMIT)
            return -ZD_EINVAL;
        f->u.streams_blocked.bidi = (t == ZQF_STREAMS_BLOCKED_BIDI);
        return (int)off;
    case ZQF_NEW_CONNECTION_ID:
        if (rv(buf, len, &off, &f->u.new_cid.seq) || rv(buf, len, &off, &f->u.new_cid.retire_prior))
            return -ZD_EINVAL;
        if (off >= len)
            return -ZD_EINVAL;
        f->u.new_cid.cid_len = buf[off++];
        if (cid_check(f->u.new_cid.seq, f->u.new_cid.retire_prior, f->u.new_cid.cid_len) != 0)
            return -ZD_EINVAL;
        if (rbytes(buf, len, &off, f->u.new_cid.cid_len, &p) != 0)
            return -ZD_EINVAL;
        zd_memcpy(f->u.new_cid.cid, p, f->u.new_cid.cid_len);
        if (rbytes(buf, len, &off, ZQUIC_TOKEN_LEN, &p) != 0)
            return -ZD_EINVAL;
        zd_memcpy(f->u.new_cid.token, p, ZQUIC_TOKEN_LEN);
        return (int)off;
    case ZQF_RETIRE_CONNECTION_ID:
        if (rv(buf, len, &off, &f->u.retire_cid.seq))
            return -ZD_EINVAL;
        return (int)off;
    case ZQF_PATH_CHALLENGE:
    case ZQF_PATH_RESPONSE:
        if (rbytes(buf, len, &off, 8, &p) != 0)
            return -ZD_EINVAL;
        zd_memcpy(f->u.path.data, p, 8);
        return (int)off;
    case ZQF_CONNECTION_CLOSE_TRANSPORT:
        if (rv(buf, len, &off, &f->u.close.error) || rv(buf, len, &off, &f->u.close.frame_type) ||
            rv(buf, len, &off, &n))
            return -ZD_EINVAL;
        if (rbytes(buf, len, &off, n, &p) != 0)
            return -ZD_EINVAL;
        f->u.close.reason = p;
        f->u.close.reason_len = (size_t)n;
        return (int)off;
    case ZQF_CONNECTION_CLOSE_APP:
        if (rv(buf, len, &off, &f->u.close.error) || rv(buf, len, &off, &n))
            return -ZD_EINVAL;
        if (rbytes(buf, len, &off, n, &p) != 0)
            return -ZD_EINVAL;
        f->u.close.reason = p;
        f->u.close.reason_len = (size_t)n;
        return (int)off;
    default:
        return -ZD_EINVAL; /* unknown frame type: FRAME_ENCODING_ERROR */
    }
}

int zquic_frame_write(uint8_t *out, size_t cap, const struct zquic_frame *f) {
    size_t off = 0;
    uint32_t i;
    int r = 0;
    if (!out || !f)
        return -ZD_EINVAL;
    switch (f->type) {
    case ZQF_PADDING:
        if (cap < 1)
            return -ZD_EOVERFLOW;
        out[0] = 0;
        return 1;
    case ZQF_PING:
    case ZQF_HANDSHAKE_DONE:
        return wv(out, cap, &off, f->type) == 0 ? (int)off : -ZD_EOVERFLOW;
    case ZQF_ACK:
    case ZQF_ACK_ECN:
        if (f->u.ack.range_count > ZQUIC_ACK_RANGES_MAX)
            return -ZD_EINVAL;
        if (ack_check(f->u.ack.largest, f->u.ack.first_range, f->u.ack.range_count, f->u.ack.ranges) != 0)
            return -ZD_EINVAL;
        if ((f->type == ZQF_ACK_ECN) != (f->u.ack.has_ecn != 0))
            return -ZD_EINVAL;
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.ack.largest));
        W(wv(out, cap, &off, f->u.ack.delay));
        W(wv(out, cap, &off, f->u.ack.range_count));
        W(wv(out, cap, &off, f->u.ack.first_range));
        for (i = 0; i < f->u.ack.range_count && r == 0; ++i) {
            W(wv(out, cap, &off, f->u.ack.ranges[i].gap));
            W(wv(out, cap, &off, f->u.ack.ranges[i].length));
        }
        if (r == 0 && f->u.ack.has_ecn) {
            W(wv(out, cap, &off, f->u.ack.ect0));
            W(wv(out, cap, &off, f->u.ack.ect1));
            W(wv(out, cap, &off, f->u.ack.ecn_ce));
        }
        return r != 0 ? r : (int)off;
    case ZQF_RESET_STREAM:
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.reset.stream));
        W(wv(out, cap, &off, f->u.reset.error));
        W(wv(out, cap, &off, f->u.reset.final_size));
        return r != 0 ? r : (int)off;
    case ZQF_STOP_SENDING:
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.stop.stream));
        W(wv(out, cap, &off, f->u.stop.error));
        return r != 0 ? r : (int)off;
    case ZQF_CRYPTO:
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.crypto.offset));
        W(wv(out, cap, &off, f->u.crypto.len));
        W(wbytes(out, cap, &off, f->u.crypto.data, f->u.crypto.len));
        return r != 0 ? r : (int)off;
    case ZQF_NEW_TOKEN:
        if (f->u.new_token.len == 0)
            return -ZD_EINVAL;
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.new_token.len));
        W(wbytes(out, cap, &off, f->u.new_token.token, f->u.new_token.len));
        return r != 0 ? r : (int)off;
    case ZQF_STREAM: {
        uint64_t t = ZQF_STREAM | 4 | 2 | (f->u.stream.fin ? 1 : 0);
        W(wv(out, cap, &off, t));
        W(wv(out, cap, &off, f->u.stream.stream));
        W(wv(out, cap, &off, f->u.stream.offset));
        W(wv(out, cap, &off, f->u.stream.len));
        W(wbytes(out, cap, &off, f->u.stream.data, f->u.stream.len));
        return r != 0 ? r : (int)off;
    }
    case ZQF_MAX_DATA:
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.max_data.value));
        return r != 0 ? r : (int)off;
    case ZQF_MAX_STREAM_DATA:
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.max_stream_data.stream));
        W(wv(out, cap, &off, f->u.max_stream_data.value));
        return r != 0 ? r : (int)off;
    case ZQF_MAX_STREAMS_BIDI:
    case ZQF_MAX_STREAMS_UNI:
        if (f->u.max_streams.value > MAX_STREAMS_LIMIT)
            return -ZD_EINVAL;
        W(wv(out, cap, &off, f->u.max_streams.bidi ? ZQF_MAX_STREAMS_BIDI : ZQF_MAX_STREAMS_UNI));
        W(wv(out, cap, &off, f->u.max_streams.value));
        return r != 0 ? r : (int)off;
    case ZQF_DATA_BLOCKED:
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.data_blocked.value));
        return r != 0 ? r : (int)off;
    case ZQF_STREAM_DATA_BLOCKED:
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.stream_data_blocked.stream));
        W(wv(out, cap, &off, f->u.stream_data_blocked.value));
        return r != 0 ? r : (int)off;
    case ZQF_STREAMS_BLOCKED_BIDI:
    case ZQF_STREAMS_BLOCKED_UNI:
        if (f->u.streams_blocked.value > MAX_STREAMS_LIMIT)
            return -ZD_EINVAL;
        W(wv(out, cap, &off, f->u.streams_blocked.bidi ? ZQF_STREAMS_BLOCKED_BIDI : ZQF_STREAMS_BLOCKED_UNI));
        W(wv(out, cap, &off, f->u.streams_blocked.value));
        return r != 0 ? r : (int)off;
    case ZQF_NEW_CONNECTION_ID: {
        uint8_t b;
        if (cid_check(f->u.new_cid.seq, f->u.new_cid.retire_prior, f->u.new_cid.cid_len) != 0)
            return -ZD_EINVAL;
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.new_cid.seq));
        W(wv(out, cap, &off, f->u.new_cid.retire_prior));
        b = f->u.new_cid.cid_len;
        W(wbytes(out, cap, &off, &b, 1));
        W(wbytes(out, cap, &off, f->u.new_cid.cid, f->u.new_cid.cid_len));
        W(wbytes(out, cap, &off, f->u.new_cid.token, ZQUIC_TOKEN_LEN));
        return r != 0 ? r : (int)off;
    }
    case ZQF_RETIRE_CONNECTION_ID:
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.retire_cid.seq));
        return r != 0 ? r : (int)off;
    case ZQF_PATH_CHALLENGE:
    case ZQF_PATH_RESPONSE:
        W(wv(out, cap, &off, f->type));
        W(wbytes(out, cap, &off, f->u.path.data, 8));
        return r != 0 ? r : (int)off;
    case ZQF_CONNECTION_CLOSE_TRANSPORT:
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.close.error));
        W(wv(out, cap, &off, f->u.close.frame_type));
        W(wv(out, cap, &off, f->u.close.reason_len));
        W(wbytes(out, cap, &off, f->u.close.reason, f->u.close.reason_len));
        return r != 0 ? r : (int)off;
    case ZQF_CONNECTION_CLOSE_APP:
        W(wv(out, cap, &off, f->type));
        W(wv(out, cap, &off, f->u.close.error));
        W(wv(out, cap, &off, f->u.close.reason_len));
        W(wbytes(out, cap, &off, f->u.close.reason, f->u.close.reason_len));
        return r != 0 ? r : (int)off;
    default:
        return -ZD_EINVAL;
    }
}
