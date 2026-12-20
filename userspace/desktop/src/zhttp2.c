/* HTTP/2 framing layer.  See zhttp2.h. */

#include <zeroos/desktop/zhttp2.h>

const uint8_t zhttp2_preface[ZHTTP2_PREFACE_LEN] = {
    'P', 'R', 'I', ' ', '*', ' ', 'H', 'T', 'T', 'P', '/', '2', '.', '0', '\r', '\n', '\r', '\n',
    'S', 'M', '\r', '\n', '\r', '\n'};

void zhttp2_settings_default(struct zhttp2_settings *s) {
    s->header_table_size = 4096;
    s->enable_push = 1;
    s->max_concurrent = 0xffffffffu; /* unlimited until the peer says otherwise */
    s->initial_window = 65535;
    s->max_frame = ZHTTP2_DEFAULT_MAX_FRAME;
    s->max_header_list = 0xffffffffu;
}

int zhttp2_parse_frame_header(const uint8_t *p, uint32_t avail, uint32_t max_frame,
                              struct zhttp2_frame *f) {
    if (!p || !f || avail < ZHTTP2_HEADER_LEN)
        return -ZD_EINVAL;
    f->len = ((uint32_t)p[0] << 16) | ((uint32_t)p[1] << 8) | p[2];
    f->type = p[3];
    f->flags = p[4];
    /* the high bit of the stream id is reserved and must be ignored */
    f->stream = (((uint32_t)p[5] << 24) | ((uint32_t)p[6] << 16) |
                 ((uint32_t)p[7] << 8) | p[8]) & 0x7fffffffu;
    if (f->len > max_frame)
        return -ZD_EOVERFLOW;
    return 0;
}

int zhttp2_write_frame_header(uint8_t out[ZHTTP2_HEADER_LEN], uint32_t len,
                              uint8_t type, uint8_t flags, uint32_t stream) {
    if (!out || len > ZHTTP2_MAX_FRAME_LIMIT || (stream & 0x80000000u))
        return -ZD_EINVAL;
    out[0] = (uint8_t)(len >> 16);
    out[1] = (uint8_t)(len >> 8);
    out[2] = (uint8_t)len;
    out[3] = type;
    out[4] = flags;
    out[5] = (uint8_t)(stream >> 24);
    out[6] = (uint8_t)(stream >> 16);
    out[7] = (uint8_t)(stream >> 8);
    out[8] = (uint8_t)stream;
    return 0;
}

int zhttp2_check_frame_rules(const struct zhttp2_frame *f) {
    if (!f)
        return -ZD_EINVAL;
    switch (f->type) {
    case ZHTTP2_T_DATA:
    case ZHTTP2_T_HEADERS:
    case ZHTTP2_T_CONTINUATION:
    case ZHTTP2_T_PUSH_PROMISE:
        return f->stream == 0 ? -ZD_EINVAL : 0;
    case ZHTTP2_T_PRIORITY:
        if (f->stream == 0 || f->len != 5)
            return -ZD_EINVAL;
        return 0;
    case ZHTTP2_T_RST_STREAM:
        if (f->stream == 0 || f->len != 4)
            return -ZD_EINVAL;
        return 0;
    case ZHTTP2_T_SETTINGS:
        if (f->stream != 0 || f->len % 6 != 0)
            return -ZD_EINVAL;
        if ((f->flags & ZHTTP2_F_ACK) && f->len != 0)
            return -ZD_EINVAL;
        return 0;
    case ZHTTP2_T_PING:
        if (f->stream != 0 || f->len != 8)
            return -ZD_EINVAL;
        return 0;
    case ZHTTP2_T_GOAWAY:
        if (f->stream != 0 || f->len < 8)
            return -ZD_EINVAL;
        return 0;
    case ZHTTP2_T_WINDOW_UPDATE:
        if (f->len != 4)
            return -ZD_EINVAL;
        return 0;
    default:
        return 0; /* unknown types are ignored (RFC 7540 4.1) */
    }
}

int zhttp2_apply_settings(struct zhttp2_settings *s, const uint8_t *payload, uint32_t len) {
    uint32_t i;
    if (!s || (!payload && len) || len % 6 != 0)
        return -ZD_EINVAL;
    for (i = 0; i < len; i += 6) {
        uint16_t id = (uint16_t)(((uint16_t)payload[i] << 8) | payload[i + 1]);
        uint32_t v = ((uint32_t)payload[i + 2] << 24) | ((uint32_t)payload[i + 3] << 16) |
                     ((uint32_t)payload[i + 4] << 8) | payload[i + 5];
        switch (id) {
        case ZHTTP2_S_HEADER_TABLE_SIZE:
            s->header_table_size = v;
            break;
        case ZHTTP2_S_ENABLE_PUSH:
            if (v > 1)
                return -ZD_EINVAL;
            s->enable_push = v;
            break;
        case ZHTTP2_S_MAX_CONCURRENT:
            s->max_concurrent = v;
            break;
        case ZHTTP2_S_INITIAL_WINDOW:
            if (v > (uint32_t)ZHTTP2_WINDOW_MAX)
                return -ZD_EPERM; /* FLOW_CONTROL_ERROR, RFC 7540 6.5.2 */
            s->initial_window = v;
            break;
        case ZHTTP2_S_MAX_FRAME_SIZE:
            if (v < ZHTTP2_DEFAULT_MAX_FRAME || v > ZHTTP2_MAX_FRAME_LIMIT)
                return -ZD_EINVAL;
            s->max_frame = v;
            break;
        case ZHTTP2_S_MAX_HEADER_LIST:
            s->max_header_list = v;
            break;
        default:
            break; /* unknown settings are ignored (RFC 7540 6.5.2) */
        }
    }
    return 0;
}

int zhttp2_window_credit(struct zhttp2_window *w, uint32_t inc) {
    if (!w)
        return -ZD_EINVAL;
    if (inc == 0 || inc > (uint32_t)ZHTTP2_WINDOW_MAX)
        return -ZD_EINVAL; /* a zero increment is PROTOCOL_ERROR */
    if (w->value + (int64_t)inc > ZHTTP2_WINDOW_MAX)
        return -ZD_EPERM; /* FLOW_CONTROL_ERROR: window would exceed 2^31-1 */
    w->value += inc;
    return 0;
}

int zhttp2_window_consume(struct zhttp2_window *w, uint32_t n) {
    if (!w)
        return -ZD_EINVAL;
    if ((int64_t)n > w->value)
        return -ZD_EPERM; /* sender exceeded the peer's window */
    w->value -= n;
    return 0;
}

int zhttp2_cont_step(struct zhttp2_cont_guard *g, const struct zhttp2_frame *f) {
    if (!g || !f)
        return -ZD_EINVAL;
    if (g->active) {
        if (f->type != ZHTTP2_T_CONTINUATION || f->stream != g->stream)
            return -ZD_EINVAL; /* only CONTINUATION may interleave */
        if (++g->count > ZHTTP2_MAX_CONTINUATIONS)
            return -ZD_EINVAL; /* flood guard */
        if (f->flags & ZHTTP2_F_END_HEADERS) {
            g->active = 0;
            g->count = 0;
        }
        return 0;
    }
    if (f->type == ZHTTP2_T_CONTINUATION)
        return -ZD_EINVAL; /* no open header block */
    if (f->type == ZHTTP2_T_HEADERS && !(f->flags & ZHTTP2_F_END_HEADERS)) {
        g->active = 1;
        g->stream = f->stream;
        g->count = 0;
    }
    return 0;
}
