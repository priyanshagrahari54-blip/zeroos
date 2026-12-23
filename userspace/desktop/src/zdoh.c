/* DNS wire format for DoH.  See zdoh.h. */

#include <zeroos/desktop/zdoh.h>

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static uint16_t get16(const uint8_t *p) {
    return (uint16_t)(((uint16_t)p[0] << 8) | p[1]);
}

int zdoh_build_query(const char *name, uint16_t qtype, uint8_t *out, uint32_t cap) {
    uint32_t pos = 12, i = 0, total = 0;
    if (!name || !out)
        return -ZD_EINVAL;
    if (cap < 12)
        return -ZD_EOVERFLOW;
    zd_memset(out, 0, 12);
    put16(out + 2, 0x0100); /* RD */
    put16(out + 4, 1);      /* QDCOUNT */
    if (name[0] == '\0') { /* the root name: a single zero label */
        if (cap < 12 + 1 + 4)
            return -ZD_EOVERFLOW;
        out[pos++] = 0;
    } else {
        while (name[i]) {
            uint32_t start = i, lab;
            while (name[i] && name[i] != '.')
                ++i;
            lab = i - start;
            if (lab == 0 || lab > 63)
                return -ZD_EINVAL;
            total += lab + 1;
            if (total + 1 > ZDOH_MAX_NAME)
                return -ZD_EINVAL;
            if (pos + 1 + lab > cap)
                return -ZD_EOVERFLOW;
            out[pos++] = (uint8_t)lab;
            zd_memcpy(out + pos, name + start, lab);
            pos += lab;
            if (name[i] == '.') {
                ++i;
                if (name[i] == '\0')
                    return -ZD_EINVAL; /* trailing dot not accepted here */
            }
        }
        if (pos + 1 > cap)
            return -ZD_EOVERFLOW;
        out[pos++] = 0;
    }
    if (pos + 4 > cap)
        return -ZD_EOVERFLOW;
    put16(out + pos, qtype);
    put16(out + pos + 2, ZDOH_CLASS_IN);
    return (int)(pos + 4);
}

/* Skips (or decodes the length of) a name at msg[*off].  Compression pointers
 * must point strictly before the pointer itself, which rules out loops. */
static int skip_name(const uint8_t *msg, uint32_t len, uint32_t *off) {
    uint32_t p = *off, after = 0, hops = 0, total = 0;
    int jumped = 0;
    for (;;) {
        uint8_t l;
        if (p >= len)
            return -ZD_EINVAL;
        l = msg[p];
        if ((l & 0xc0) == 0xc0) { /* compression pointer */
            uint32_t target;
            if (p + 1 >= len)
                return -ZD_EINVAL;
            target = (uint32_t)(((l & 0x3f) << 8) | msg[p + 1]);
            if (target >= p)
                return -ZD_EINVAL; /* forward or self pointer */
            if (!jumped) {
                after = p + 2;
                jumped = 1;
            }
            if (++hops > 32)
                return -ZD_EINVAL;
            p = target;
            continue;
        }
        if (l & 0xc0)
            return -ZD_EINVAL; /* 0x40 and 0x80 label types are reserved */
        if (l == 0) {
            p += 1;
            break;
        }
        if (p + 1 + l > len)
            return -ZD_EINVAL;
        total += l + 1;
        if (total > ZDOH_MAX_NAME)
            return -ZD_EINVAL;
        p += 1 + l;
    }
    *off = jumped ? after : p;
    return 0;
}

int zdoh_parse_response(const uint8_t *msg, uint32_t len, struct zdoh_response *out) {
    uint32_t off = 12, i;
    uint16_t flags, qd, an;
    if (!msg || !out || len < 12)
        return -ZD_EINVAL;
    zd_memset(out, 0, sizeof(*out));
    flags = get16(msg + 2);
    if (!(flags & 0x8000))
        return -ZD_EINVAL; /* QR must be set in a response */
    out->rcode = flags & 0x0f;
    qd = get16(msg + 4);
    an = get16(msg + 6);
    out->ancount = an;
    /* questions: name, type, class */
    for (i = 0; i < qd; ++i) {
        if (skip_name(msg, len, &off) != 0)
            return -ZD_EINVAL;
        if (off + 4 > len)
            return -ZD_EINVAL;
        off += 4;
    }
    /* answers: every record must be well formed, even those not stored */
    for (i = 0; i < an; ++i) {
        uint16_t type, rdlen;
        uint32_t ttl;
        if (skip_name(msg, len, &off) != 0)
            return -ZD_EINVAL;
        if (off + 10 > len)
            return -ZD_EINVAL;
        type = get16(msg + off);
        ttl = ((uint32_t)msg[off + 4] << 24) | ((uint32_t)msg[off + 5] << 16) |
              ((uint32_t)msg[off + 6] << 8) | msg[off + 7];
        rdlen = get16(msg + off + 8);
        off += 10;
        if (rdlen > len - off)
            return -ZD_EINVAL;
        if (type == ZDOH_TYPE_A && rdlen == 4 && out->stored < ZDOH_MAX_ANSWERS) {
            struct zdoh_rr *r = &out->rr[out->stored++];
            r->type = type;
            r->ttl = ttl;
            zd_memcpy(r->data, msg + off, 4);
            r->data_len = 4;
        } else if (type == ZDOH_TYPE_AAAA && rdlen == 16 && out->stored < ZDOH_MAX_ANSWERS) {
            struct zdoh_rr *r = &out->rr[out->stored++];
            r->type = type;
            r->ttl = ttl;
            zd_memcpy(r->data, msg + off, 16);
            r->data_len = 16;
        }
        off += rdlen;
    }
    return 0;
}
