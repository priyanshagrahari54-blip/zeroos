#include <zeroos/desktop/webhttp.h>

/* Message layer.  See webhttp.h for the security framing rules. */

static int is_tchar(uint8_t c) {
    if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'))
        return 1;
    switch (c) {
    case '!': case '#': case '$': case '%': case '&': case '\'': case '*':
    case '+': case '-': case '.': case '^': case '_': case '`': case '|': case '~':
        return 1;
    default:
        return 0;
    }
}

/* Field values may carry HTAB and visible ASCII, plus obs-text (>= 0x80). */
static int is_value_byte(uint8_t c) {
    if (c == '\t') return 1;
    if (c < 0x20 || c == 0x7f) return 0;
    return 1;
}

static int ci_equal(const char *a, uint32_t al, const char *b, uint32_t bl) {
    uint32_t i;
    if (al != bl) return 0;
    for (i = 0; i < al; ++i) {
        uint8_t x = (uint8_t)a[i], y = (uint8_t)b[i];
        if (x >= 'A' && x <= 'Z') x = (uint8_t)(x + 32);
        if (y >= 'A' && y <= 'Z') y = (uint8_t)(y + 32);
        if (x != y) return 0;
    }
    return 1;
}

static int ci_eq_str(const char *a, uint32_t al, const char *lit) {
    uint32_t n = 0;
    while (lit[n]) ++n;
    return ci_equal(a, al, lit, n);
}

static int append_bytes(uint8_t *out, uint32_t cap, uint32_t *len, const char *s) {
    uint32_t n = 0;
    while (s[n]) ++n;
    if (*len + n > cap) return -ZD_EOVERFLOW;
    zd_memcpy(out + *len, s, n);
    *len += n;
    return 0;
}

static int host_ok(const char *host) {
    uint32_t n = 0;
    if (!host || !host[0]) return 0;
    while (host[n]) {
        uint8_t c = (uint8_t)host[n];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '-' || c == '.' || c == ':' || c == '[' || c == ']'))
            return 0;
        ++n;
    }
    return n <= 261;
}

static int path_ok(const char *path) {
    uint32_t n = 0;
    if (!path || path[0] != '/') return 0;
    while (path[n]) {
        uint8_t c = (uint8_t)path[n];
        if (c <= 0x20 || c >= 0x7f || c == '#') return 0;
        ++n;
    }
    return n <= 2048;
}

int wh_request_build(uint8_t *out, uint32_t cap, uint8_t method, const char *host,
                     const char *path, uint8_t connection_close) {
    uint32_t len = 0;
    const char *verb;
    int r;
    switch (method) {
    case WH_GET: verb = "GET "; break;
    case WH_HEAD: verb = "HEAD "; break;
    case WH_POST: verb = "POST "; break;
    default: return -ZD_EINVAL;
    }
    if (!host_ok(host) || !path_ok(path)) return -ZD_EINVAL;
    if ((r = append_bytes(out, cap, &len, verb)) != 0) return r;
    if ((r = append_bytes(out, cap, &len, path)) != 0) return r;
    if ((r = append_bytes(out, cap, &len, " HTTP/1.1\r\nHost: ")) != 0) return r;
    if ((r = append_bytes(out, cap, &len, host)) != 0) return r;
    if ((r = append_bytes(out, cap, &len, "\r\nUser-Agent: ZeroOS-webhttp/1\r\n"
                                          "Accept-Encoding: identity\r\n")) != 0)
        return r;
    if (connection_close &&
        (r = append_bytes(out, cap, &len, "Connection: close\r\n")) != 0)
        return r;
    if ((r = append_bytes(out, cap, &len, "\r\n")) != 0) return r;
    return (int)len;
}

void wh_parser_init(struct wh_parser *p, uint8_t no_body) {
    zd_memset(p, 0, sizeof(*p));
    p->no_body = no_body ? 1 : 0;
    p->phase = WH_PH_HEAD;
}

static int parse_length(const char *v, uint32_t vl, uint64_t *out) {
    uint64_t value = 0;
    uint32_t i;
    if (vl == 0 || vl > 19) return -ZD_EINVAL;
    for (i = 0; i < vl; ++i) {
        if (v[i] < '0' || v[i] > '9') return -ZD_EINVAL;
        value = value * 10 + (uint64_t)(v[i] - '0');
    }
    *out = value;
    return 0;
}

/* Stores one header and applies the framing semantics that matter to us. */
static int add_field(struct wh_response *r, const char *name, uint32_t nl,
                     const char *value, uint32_t vl, uint8_t *te_seen) {
    struct wh_header *h;
    if (r->count >= WH_MAX_HEADERS) return -ZD_EOVERFLOW;
    if ((uint32_t)r->store_used + nl + vl > WH_STORE_MAX) return -ZD_EOVERFLOW;
    h = &r->hdr[r->count++];
    h->name_off = r->store_used;
    h->name_len = (uint16_t)nl;
    zd_memcpy(r->store + r->store_used, name, nl);
    r->store_used = (uint16_t)(r->store_used + nl);
    h->value_off = r->store_used;
    h->value_len = (uint16_t)vl;
    zd_memcpy(r->store + r->store_used, value, vl);
    r->store_used = (uint16_t)(r->store_used + vl);

    if (ci_eq_str(name, nl, "content-length")) {
        uint64_t v;
        if (parse_length(value, vl, &v) != 0) return -ZD_EINVAL;
        if (r->has_length && r->content_length != v) return -ZD_EINVAL;
        r->has_length = 1;
        r->content_length = v;
    } else if (ci_eq_str(name, nl, "transfer-encoding")) {
        if (*te_seen) return -ZD_EINVAL;
        *te_seen = 1;
        if (!ci_eq_str(value, vl, "chunked")) return -ZD_EINVAL;
        r->chunked = 1;
    } else if (ci_eq_str(name, nl, "connection")) {
        if (ci_eq_str(value, vl, "close")) r->connection_close = 1;
    }
    return 0;
}

static int parse_status_line(struct wh_response *r, const uint8_t *line, uint32_t len) {
    uint32_t i;
    if (len < 12) return -ZD_EINVAL;
    if (zd_memcmp(line, "HTTP/1.", 7) != 0) return -ZD_EINVAL;
    if (line[7] == '0') r->version_minor = 0;
    else if (line[7] == '1') r->version_minor = 1;
    else return -ZD_EINVAL;
    if (line[8] != ' ') return -ZD_EINVAL;
    if (line[9] < '1' || line[9] > '5') return -ZD_EINVAL;
    if (line[10] < '0' || line[10] > '9' || line[11] < '0' || line[11] > '9')
        return -ZD_EINVAL;
    r->status = (uint16_t)((line[9] - '0') * 100 + (line[10] - '0') * 10 + (line[11] - '0'));
    if (r->status < 100) return -ZD_EINVAL;
    if (len > 12 && line[12] != ' ') return -ZD_EINVAL;
    for (i = 13; i < len; ++i)
        if (!is_value_byte(line[i])) return -ZD_EINVAL;
    return 0;
}

/* Parses the complete header block (ends with CRLFCRLF) into r. */
static int parse_block(struct wh_response *r, const uint8_t *block, uint32_t len) {
    uint32_t pos = 0, line_no = 0;
    uint8_t te_seen = 0;
    int rc;
    zd_memset(r, 0, sizeof(*r));
    for (;;) {
        uint32_t start = pos, end;
        /* find CRLF; a bare CR or LF is a syntax error */
        for (;;) {
            if (pos + 1 >= len) return -ZD_EINVAL;
            if (block[pos] == '\r') {
                if (block[pos + 1] != '\n') return -ZD_EINVAL;
                break;
            }
            if (block[pos] == '\n') return -ZD_EINVAL;
            ++pos;
        }
        end = pos;
        pos += 2;
        if (end == start) {
            /* blank line: end of block, and it must be the last thing in it */
            if (line_no == 0) return -ZD_EINVAL;
            if (pos != len) return -ZD_EINVAL;
            /* framing: both headers at once is the classic smuggling vector */
            if (r->has_length && r->chunked) return -ZD_EINVAL;
            return 0;
        }
        if (line_no == 0) {
            if ((rc = parse_status_line(r, block + start, end - start)) != 0) return rc;
        } else {
            const uint8_t *line = block + start;
            uint32_t n = end - start, colon, nl, vs, ve, i;
            if (line[0] == ' ' || line[0] == '\t') return -ZD_EINVAL; /* obs-fold */
            for (colon = 0; colon < n && line[colon] != ':'; ++colon)
                if (!is_tchar(line[colon])) return -ZD_EINVAL;
            if (colon == 0 || colon >= n) return -ZD_EINVAL;
            nl = colon;
            vs = colon + 1;
            while (vs < n && (line[vs] == ' ' || line[vs] == '\t')) ++vs;
            ve = n;
            while (ve > vs && (line[ve - 1] == ' ' || line[ve - 1] == '\t')) --ve;
            for (i = vs; i < ve; ++i)
                if (!is_value_byte(line[i])) return -ZD_EINVAL;
            if ((rc = add_field(r, (const char *)line, nl, (const char *)line + vs,
                                ve - vs, &te_seen)) != 0)
                return rc;
        }
        ++line_no;
    }
}

/* Decides the body phase once the head is complete. */
static void choose_body(struct wh_parser *p) {
    struct wh_response *r = &p->resp;
    if (p->no_body || r->status == 204 || r->status == 304) {
        p->phase = WH_PH_DONE;
    } else if (r->chunked) {
        p->phase = WH_PH_BODY_CHUNK_SIZE;
        p->chunk_digits = 0;
        p->body_left = 0;
    } else if (r->has_length) {
        p->body_left = r->content_length;
        p->phase = (p->body_left == 0) ? WH_PH_DONE : WH_PH_BODY_LENGTH;
    } else {
        p->phase = WH_PH_BODY_UNTIL_CLOSE;
    }
    p->headers_ready = 1;
}

static int hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static uint32_t copy_out(uint8_t *dst, uint32_t dst_room, const uint8_t *src,
                         uint32_t src_avail, uint64_t limit) {
    uint32_t n = src_avail;
    if (n > dst_room) n = dst_room;
    if ((uint64_t)n > limit) n = (uint32_t)limit;
    zd_memcpy(dst, src, n);
    return n;
}

int wh_feed(struct wh_parser *p, const uint8_t *in, uint32_t in_len, uint32_t *used,
            uint8_t *body, uint32_t body_cap, uint32_t *body_n) {
    uint32_t i = 0, bn = 0;
    *used = 0;
    *body_n = 0;
    while (i < in_len) {
        uint8_t c;
        switch (p->phase) {
        case WH_PH_HEAD:
            if (p->block_len >= WH_BLOCK_MAX) return -ZD_EOVERFLOW;
            c = in[i++];
            p->block[p->block_len++] = c;
            if (p->block_len >= 4 && p->block[p->block_len - 4] == '\r' &&
                p->block[p->block_len - 3] == '\n' && p->block[p->block_len - 2] == '\r' &&
                p->block[p->block_len - 1] == '\n') {
                int rc = parse_block(&p->resp, p->block, p->block_len);
                if (rc != 0) return rc;
                if (p->resp.status >= 100 && p->resp.status < 200 && p->resp.status != 101) {
                    /* informational (100 Continue, ...): discard and read the final head */
                    zd_memset(&p->resp, 0, sizeof(p->resp));
                    p->block_len = 0;
                    break;
                }
                if (p->resp.status == 101) return -ZD_EINVAL; /* no upgrade requested */
                choose_body(p);
                if (p->phase == WH_PH_DONE) {
                    *used = i;
                    return WH_DONE;
                }
            }
            break;

        case WH_PH_BODY_LENGTH:
        case WH_PH_BODY_UNTIL_CLOSE:
        case WH_PH_BODY_CHUNK_DATA: {
            uint32_t room = body_cap - bn;
            uint32_t n;
            uint64_t limit = (p->phase == WH_PH_BODY_UNTIL_CLOSE) ? (uint64_t)-1 : p->body_left;
            if (room == 0) { *used = i; *body_n = bn; return WH_NEED_MORE; }
            n = copy_out(body + bn, room, in + i, in_len - i, limit);
            bn += n;
            i += n;
            p->body_total += n;
            if (p->phase != WH_PH_BODY_UNTIL_CLOSE) {
                p->body_left -= n;
                if (p->body_left == 0) {
                    p->phase = (p->phase == WH_PH_BODY_LENGTH) ? WH_PH_DONE
                                                               : WH_PH_BODY_CHUNK_DATA_CR;
                    if (p->phase == WH_PH_DONE) { *used = i; *body_n = bn; return WH_DONE; }
                }
            }
            break;
        }

        case WH_PH_BODY_CHUNK_SIZE: {
            int hv;
            c = in[i++];
            hv = hex_val(c);
            if (hv >= 0) {
                if (p->chunk_digits >= WH_CHUNK_SIZE_DIGITS) return -ZD_EOVERFLOW;
                p->body_left = p->body_left * 16 + (uint64_t)hv;
                p->chunk_digits++;
            } else if (c == ';') {
                if (p->chunk_digits == 0) return -ZD_EINVAL;
                p->phase = WH_PH_BODY_CHUNK_EXT;
            } else if (c == '\r') {
                if (p->chunk_digits == 0) return -ZD_EINVAL;
                p->phase = WH_PH_BODY_CHUNK_SIZE_LF;
            } else {
                return -ZD_EINVAL;
            }
            break;
        }

        case WH_PH_BODY_CHUNK_EXT:
            c = in[i++];
            if (c == '\r') p->phase = WH_PH_BODY_CHUNK_SIZE_LF;
            else if (c == '\n' || c == 0) return -ZD_EINVAL;
            break;

        case WH_PH_BODY_CHUNK_SIZE_LF:
            c = in[i++];
            if (c != '\n') return -ZD_EINVAL;
            if (p->body_left == 0) {
                p->phase = WH_PH_BODY_TRAILER;
                p->trailer_line_len = 0;
            } else {
                p->phase = WH_PH_BODY_CHUNK_DATA;
            }
            p->chunk_digits = 0;
            break;

        case WH_PH_BODY_CHUNK_DATA_CR:
            c = in[i++];
            if (c != '\r') return -ZD_EINVAL;
            p->phase = WH_PH_BODY_CHUNK_DATA_LF;
            break;

        case WH_PH_BODY_CHUNK_DATA_LF:
            c = in[i++];
            if (c != '\n') return -ZD_EINVAL;
            p->phase = WH_PH_BODY_CHUNK_SIZE;
            p->chunk_digits = 0;
            break;

        case WH_PH_BODY_TRAILER:
            /* trailers are read and discarded until the empty line */
            c = in[i++];
            if (c == '\r') break;
            if (c == '\n') {
                if (p->trailer_line_len == 0) {
                    p->phase = WH_PH_DONE;
                    *used = i;
                    *body_n = bn;
                    return WH_DONE;
                }
                p->trailer_line_len = 0;
            } else {
                if (p->trailer_line_len < 255) p->trailer_line_len++;
            }
            break;

        case WH_PH_DONE:
            *used = i;
            *body_n = bn;
            return WH_DONE;

        default:
            return -ZD_ESTATE;
        }
    }
    *used = i;
    *body_n = bn;
    return WH_NEED_MORE;
}

int wh_eof(struct wh_parser *p) {
    if (p->phase == WH_PH_DONE) return 0;
    if (p->phase == WH_PH_BODY_UNTIL_CLOSE) {
        p->phase = WH_PH_DONE;
        return WH_DONE;
    }
    return -ZD_EINVAL;
}

const struct wh_response *wh_parser_response(const struct wh_parser *p) {
    return p->headers_ready ? &p->resp : (const struct wh_response *)0;
}

int wh_response_get(const struct wh_response *r, const char *name, const char **value,
                    uint32_t *value_len) {
    uint32_t i, nl = 0;
    while (name[nl]) ++nl;
    for (i = 0; i < r->count; ++i) {
        const struct wh_header *h = &r->hdr[i];
        if (ci_equal(r->store + h->name_off, h->name_len, name, nl)) {
            if (value) *value = r->store + h->value_off;
            if (value_len) *value_len = h->value_len;
            return 1;
        }
    }
    return 0;
}

int wh_response_from_fields(struct wh_response *out, const struct wh_field *fields,
                            uint32_t count) {
    uint32_t i;
    uint8_t te_seen = 0;
    int rc;
    zd_memset(out, 0, sizeof(*out));
    out->version_minor = 2;
    if (count == 0) return -ZD_EINVAL;
    if (fields[0].name_len != 7 || zd_memcmp(fields[0].name, ":status", 7) != 0)
        return -ZD_EINVAL;
    if (fields[0].value_len != 3) return -ZD_EINVAL;
    {
        const char *v = fields[0].value;
        if (v[0] < '1' || v[0] > '5' || v[1] < '0' || v[1] > '9' || v[2] < '0' || v[2] > '9')
            return -ZD_EINVAL;
        out->status = (uint16_t)((v[0] - '0') * 100 + (v[1] - '0') * 10 + (v[2] - '0'));
    }
    for (i = 1; i < count; ++i) {
        const struct wh_field *f = &fields[i];
        uint32_t k;
        if (f->name_len == 0) return -ZD_EINVAL;
        /* RFC 9113 8.2.1: field names are lowercase; pseudo-headers are not allowed here */
        for (k = 0; k < f->name_len; ++k) {
            uint8_t ch = (uint8_t)f->name[k];
            if ((ch >= 'A' && ch <= 'Z') || ch == ':') return -ZD_EINVAL;
        }
        /* connection-specific fields are malformed in HTTP/2 */
        if (ci_eq_str(f->name, f->name_len, "connection") ||
            ci_eq_str(f->name, f->name_len, "transfer-encoding") ||
            ci_eq_str(f->name, f->name_len, "keep-alive") ||
            ci_eq_str(f->name, f->name_len, "upgrade"))
            return -ZD_EINVAL;
        if ((rc = add_field(out, f->name, f->name_len, f->value, f->value_len, &te_seen)) != 0)
            return rc;
    }
    return 0;
}

int wh_body_check(const struct wh_response *r, uint64_t received, uint8_t end_stream) {
    if (r->has_length) {
        if (received > r->content_length) return -ZD_EOVERFLOW;
        if (end_stream && received != r->content_length) return -ZD_EINVAL;
    }
    return 0;
}

int wh_select_version(uint8_t https, uint8_t h3_ready, uint8_t h2_negotiated,
                      enum wh_version *out) {
    if (!out)
        return -ZD_EINVAL;
    if (!https) {
        *out = WH_V_1_1;
        return 0;
    }
    if (h3_ready)
        *out = WH_V_3;
    else if (h2_negotiated)
        *out = WH_V_2;
    else
        *out = WH_V_1_1;
    return 0;
}
