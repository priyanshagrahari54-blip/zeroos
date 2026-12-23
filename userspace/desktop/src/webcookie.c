/* webcookie — bounded RFC 6265-subset cookie jar.  Zero heap. */

#include <zeroos/desktop/webcookie.h>

static char to_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

static int str_eq_ci(const char *a, const char *b) {
    uint32_t i = 0;
    if (!a || !b)
        return 0;
    while (a[i] && b[i]) {
        if (to_lower(a[i]) != to_lower(b[i]))
            return 0;
        ++i;
    }
    return a[i] == 0 && b[i] == 0;
}

static uint32_t str_len(const char *s) {
    uint32_t n = 0;
    if (!s)
        return 0;
    while (s[n])
        ++n;
    return n;
}

/* bounded copy: returns 0 on success, -1 when src does not fit */
static int copy_b(char *dst, uint32_t cap, const char *src, uint32_t n) {
    uint32_t i;
    if (n + 1 > cap)
        return -1;
    for (i = 0; i < n; ++i)
        dst[i] = src[i];
    dst[n] = 0;
    return 0;
}

/* days since 1970-01-01 for a civil date (proleptic Gregorian) */
static int64_t days_from_civil(int y, int m, int d) {
    int64_t era, yoe, doy, doe;
    y -= m <= 2;
    era = (y >= 0 ? y : y - 399) / 400;
    yoe = y - era * 400;
    doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static int parse_uint(const char *s, uint32_t n, uint32_t *out) {
    uint32_t i, v = 0;
    if (n == 0 || n > 10)
        return -1;
    for (i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9')
            return -1;
        v = v * 10 + (uint32_t)(s[i] - '0');
    }
    *out = v;
    return 0;
}

static int month_num(const char *m) {
    static const char *names[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                   "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };
    int i;
    for (i = 0; i < 12; ++i) {
        if (m[0] == names[i][0] && m[1] == names[i][1] && m[2] == names[i][2])
            return i + 1;
    }
    return -1;
}

/* Expires: "Wdy, DD Mon YYYY HH:MM:SS GMT" (RFC 6265 preferred form) */
static int parse_expires(const char *s, uint32_t n, uint64_t *out_ms) {
    uint32_t i = 0, day, year, hh, mm, ss;
    int mon;
    int64_t days;
    if (n < 29)
        return -1;
    while (i < n && s[i] != ',')
        ++i;
    if (i + 25 > n)
        return -1;
    ++i; /* comma */
    if (s[i] == ' ')
        ++i;
    if (parse_uint(s + i, 2, &day) != 0)
        return -1;
    i += 2;
    if (s[i] != ' ')
        return -1;
    ++i;
    mon = month_num(s + i);
    if (mon < 0)
        return -1;
    i += 3;
    if (s[i] != ' ')
        return -1;
    ++i;
    if (parse_uint(s + i, 4, &year) != 0)
        return -1;
    i += 4;
    if (s[i] != ' ')
        return -1;
    ++i;
    if (parse_uint(s + i, 2, &hh) != 0 || s[i + 2] != ':')
        return -1;
    i += 3;
    if (parse_uint(s + i, 2, &mm) != 0 || s[i + 2] != ':')
        return -1;
    i += 3;
    if (parse_uint(s + i, 2, &ss) != 0)
        return -1;
    if (day == 0 || day > 31 || hh > 23 || mm > 59 || ss > 59)
        return -1;
    days = days_from_civil((int)year, mon, (int)day);
    *out_ms = (uint64_t)(days * 86400 + hh * 3600 + mm * 60 + ss) * 1000u;
    return 0;
}

/* domain-match: host equals domain, or host ends with "." + domain */
static int domain_match(const char *host, const char *domain) {
    uint32_t hl = str_len(host), dl = str_len(domain), i;
    if (dl == 0 || hl < dl)
        return 0;
    for (i = 0; i < dl; ++i) {
        if (to_lower(host[hl - dl + i]) != domain[i])
            return 0;
    }
    if (hl == dl)
        return 1;
    return host[hl - dl - 1] == '.';
}

/* cookie-path match: request path equals or is under cookie path */
static int path_match(const char *cookie_path, const char *req_path) {
    uint32_t cl = str_len(cookie_path), rl = str_len(req_path), i;
    if (cl == 0 || rl == 0)
        return cl <= 1;
    if (rl < cl)
        return 0;
    for (i = 0; i < cl; ++i) {
        if (cookie_path[i] != req_path[i])
            return 0;
    }
    return cl == rl || cookie_path[cl - 1] == '/' || req_path[cl] == '/';
}

static void default_path(const char *req_path, char *out, uint32_t cap) {
    uint32_t n = str_len(req_path), i = n, k = 0;
    if (n == 0 || req_path[0] != '/') {
        out[0] = '/';
        out[1] = 0;
        return;
    }
    while (i > 0 && req_path[i - 1] != '/')
        --i;
    /* i = length of the directory prefix incl. leading slash */
    if (i <= 1) {
        out[0] = '/';
        out[1] = 0;
        return;
    }
    while (k + 1 < cap && k < i - 1) {
        out[k] = req_path[k];
        ++k;
    }
    out[k] = 0;
}

static int find_slot(struct zd_cookiejar *j, const char *name,
                     const char *domain) {
    uint32_t i;
    for (i = 0; i < ZD_COOKIE_MAX; ++i) {
        if (j->cookies[i].used && str_eq_ci(j->cookies[i].name, name) &&
            str_eq_ci(j->cookies[i].domain, domain))
            return (int)i;
    }
    return -1;
}

void zd_cookiejar_init(struct zd_cookiejar *j, uint8_t private_mode) {
    if (!j)
        return;
    zd_memset(j, 0, sizeof(*j));
    j->private_mode = private_mode;
}

int zd_cookiejar_set(struct zd_cookiejar *j, const char *host,
                     const char *req_path, const char *set_cookie,
                     uint64_t now_ms) {
    char name[ZD_COOKIE_NAME], value[ZD_COOKIE_VALUE];
    char domain[ZD_COOKIE_DOMAIN], path[ZD_COOKIE_PATH];
    uint32_t i = 0, n, vn, start;
    uint64_t expires = 0;
    int secure = 0, http_only = 0, host_only = 1, persistent = 0;
    int slot;
    if (!j || !host || !req_path || !set_cookie)
        return -ZD_EINVAL;
    /* name=value */
    start = 0;
    while (set_cookie[i] && set_cookie[i] != ';' && set_cookie[i] != '=')
        ++i;
    if (set_cookie[i] != '=' || i == 0) {
        j->rejected++;
        return 1; /* reject: empty name or no value pair */
    }
    n = i;
    while (n > 0 && (set_cookie[n - 1] == ' ' || set_cookie[n - 1] == '\t'))
        --n;
    if (n == 0 || copy_b(name, sizeof(name), set_cookie + start, n) != 0) {
        j->rejected++;
        return 1;
    }
    ++i; /* '=' */
    start = i;
    while (set_cookie[i] && set_cookie[i] != ';')
        ++i;
    vn = i - start;
    while (vn > 0 && (set_cookie[start + vn - 1] == ' ' ||
                      set_cookie[start + vn - 1] == '\t'))
        --vn;
    if (copy_b(value, sizeof(value), set_cookie + start, vn) != 0) {
        j->rejected++;
        return 1;
    }
    /* default domain + path */
    if (copy_b(domain, sizeof(domain), host, str_len(host)) != 0) {
        j->rejected++;
        return 1;
    }
    {
        uint32_t k;
        for (k = 0; domain[k]; ++k)
            domain[k] = to_lower(domain[k]);
    }
    default_path(req_path, path, sizeof(path));
    /* attributes */
    while (set_cookie[i] == ';') {
        uint32_t a_start, a_len;
        ++i;
        while (set_cookie[i] == ' ')
            ++i;
        a_start = i;
        while (set_cookie[i] && set_cookie[i] != ';' && set_cookie[i] != '=')
            ++i;
        a_len = i - a_start;
        if (set_cookie[i] == '=') {
            uint32_t v_start, v_len;
            ++i;
            v_start = i;
            while (set_cookie[i] && set_cookie[i] != ';')
                ++i;
            v_len = i - v_start;
            while (v_len > 0 && (set_cookie[v_start + v_len - 1] == ' ' ||
                                 set_cookie[v_start + v_len - 1] == '\t'))
                --v_len;
            if (a_len == 6 &&
                to_lower(set_cookie[a_start]) == 'd' &&
                to_lower(set_cookie[a_start + 1]) == 'o' &&
                to_lower(set_cookie[a_start + 2]) == 'm' &&
                to_lower(set_cookie[a_start + 3]) == 'a' &&
                to_lower(set_cookie[a_start + 4]) == 'i' &&
                to_lower(set_cookie[a_start + 5]) == 'n') {
                char d2[ZD_COOKIE_DOMAIN];
                uint32_t k;
                if (v_len == 0 || v_len >= sizeof(d2)) {
                    j->rejected++;
                    return 1;
                }
                for (k = 0; k < v_len; ++k)
                    d2[k] = to_lower(set_cookie[v_start + k]);
                d2[v_len] = 0;
                /* trim a single leading dot (RFC 6265 §5.2.3) */
                if (d2[0] == '.') {
                    uint32_t w = 0;
                    while (d2[w + 1]) {
                        d2[w] = d2[w + 1];
                        ++w;
                    }
                    d2[w] = 0;
                }
                if (!domain_match(host, d2)) {
                    j->rejected++;
                    return 1; /* super-cookie rejected */
                }
                if (copy_b(domain, sizeof(domain), d2, str_len(d2)) != 0) {
                    j->rejected++;
                    return 1;
                }
                host_only = 0;
            } else if (a_len == 4 &&
                       to_lower(set_cookie[a_start]) == 'p' &&
                       to_lower(set_cookie[a_start + 1]) == 'a' &&
                       to_lower(set_cookie[a_start + 2]) == 't' &&
                       to_lower(set_cookie[a_start + 3]) == 'h') {
                if (v_len == 0 || set_cookie[v_start] != '/')
                    continue; /* invalid Path -> keep default */
                if (copy_b(path, sizeof(path), set_cookie + v_start, v_len) != 0) {
                    j->rejected++;
                    return 1;
                }
            } else if (a_len == 7 &&
                       to_lower(set_cookie[a_start]) == 'm' &&
                       to_lower(set_cookie[a_start + 1]) == 'a' &&
                       to_lower(set_cookie[a_start + 2]) == 'x' &&
                       to_lower(set_cookie[a_start + 3]) == '-' &&
                       to_lower(set_cookie[a_start + 4]) == 'a' &&
                       to_lower(set_cookie[a_start + 5]) == 'g' &&
                       to_lower(set_cookie[a_start + 6]) == 'e') {
                uint32_t secs;
                int neg = 0, ok;
                uint32_t p = v_start;
                if (p < v_start + v_len && (set_cookie[p] == '-' ||
                                            set_cookie[p] == '+')) {
                    neg = set_cookie[p] == '-';
                    ++p;
                }
                ok = parse_uint(set_cookie + p, v_len - (p - v_start),
                                &secs);
                if (ok != 0)
                    continue;
                persistent = 1;
                if (neg || secs == 0) {
                    /* delete: find and remove */
                    slot = find_slot(j, name, domain);
                    if (slot >= 0) {
                        j->cookies[slot].used = 0;
                        j->used--;
                    }
                    j->accepted++;
                    return 0;
                }
                expires = now_ms + (uint64_t)secs * 1000u;
            } else if (a_len == 7 &&
                       to_lower(set_cookie[a_start]) == 'e' &&
                       to_lower(set_cookie[a_start + 6]) == 's') {
                /* Expires */
                uint64_t ms;
                if (parse_expires(set_cookie + v_start, v_len, &ms) == 0) {
                    persistent = 1;
                    expires = ms;
                }
            }
        } else {
            /* flag attributes */
            if (a_len == 6 &&
                to_lower(set_cookie[a_start]) == 's' &&
                to_lower(set_cookie[a_start + 1]) == 'e' &&
                to_lower(set_cookie[a_start + 2]) == 'c' &&
                to_lower(set_cookie[a_start + 3]) == 'u' &&
                to_lower(set_cookie[a_start + 4]) == 'r' &&
                to_lower(set_cookie[a_start + 5]) == 'e')
                secure = 1;
            else if (a_len == 8 &&
                     to_lower(set_cookie[a_start]) == 'h' &&
                     to_lower(set_cookie[a_start + 1]) == 't' &&
                     to_lower(set_cookie[a_start + 2]) == 't' &&
                     to_lower(set_cookie[a_start + 3]) == 'p' &&
                     to_lower(set_cookie[a_start + 4]) == 'o' &&
                     to_lower(set_cookie[a_start + 5]) == 'n' &&
                     to_lower(set_cookie[a_start + 6]) == 'l' &&
                     to_lower(set_cookie[a_start + 7]) == 'y')
                http_only = 1;
            /* else: unknown attribute, ignored */
        }
        while (set_cookie[i] == ' ')
            ++i;
    }
    /* already expired? */
    if (persistent && expires <= now_ms) {
        slot = find_slot(j, name, domain);
        if (slot >= 0) {
            j->cookies[slot].used = 0;
            j->used--;
        }
        j->accepted++;
        return 0;
    }
    if (j->private_mode) {
        j->private_blocks++;
        return 1; /* no storage in private mode */
    }
    slot = find_slot(j, name, domain);
    if (slot < 0) {
        uint32_t k;
        if (j->used >= ZD_COOKIE_MAX) {
            j->rejected++;
            return 1;
        }
        for (k = 0; k < ZD_COOKIE_MAX; ++k) {
            if (!j->cookies[k].used) {
                slot = (int)k;
                break;
            }
        }
        j->used++;
    }
    {
        struct zd_cookie *c = &j->cookies[slot];
        zd_memset(c, 0, sizeof(*c));
        c->used = 1;
        copy_b(c->name, sizeof(c->name), name, str_len(name));
        copy_b(c->value, sizeof(c->value), value, str_len(value));
        copy_b(c->domain, sizeof(c->domain), domain, str_len(domain));
        copy_b(c->path, sizeof(c->path), path, str_len(path));
        c->expires_ms = persistent ? expires : 0;
        c->secure = (uint8_t)secure;
        c->http_only = (uint8_t)http_only;
        c->host_only = (uint8_t)host_only;
    }
    j->accepted++;
    return 0;
}

uint32_t zd_cookiejar_header(const struct zd_cookiejar *j, const char *host,
                             const char *path, int is_https,
                             uint64_t now_ms, char *out, uint32_t cap) {
    uint32_t len = 0, i, order[ZD_COOKIE_MAX], n = 0, a, b;
    if (!j || !host || !path || !out || cap == 0)
        return 0;
    out[0] = 0;
    if (j->private_mode)
        return 0; /* incognito: jar is dark */
    /* candidates: longest path first (RFC 6265 §5.4), stable by slot */
    for (i = 0; i < ZD_COOKIE_MAX; ++i) {
        const struct zd_cookie *c = &j->cookies[i];
        if (!c->used)
            continue;
        if (c->expires_ms != 0 && c->expires_ms <= now_ms)
            continue; /* expired: not sent */
        if (!domain_match(host, c->domain))
            continue;
        if (c->host_only && !str_eq_ci(host, c->domain))
            continue;
        if (!path_match(c->path, path))
            continue;
        if (c->secure && !is_https)
            continue;
        order[n++] = i;
    }
    /* insertion sort by descending path length */
    for (a = 1; a < n; ++a) {
        uint32_t v = order[a];
        b = a;
        while (b > 0 && str_len(j->cookies[order[b - 1]].path) <
                            str_len(j->cookies[v].path)) {
            order[b] = order[b - 1];
            --b;
        }
        order[b] = v;
    }
    for (a = 0; a < n; ++a) {
        const struct zd_cookie *c = &j->cookies[order[a]];
        uint32_t nl = str_len(c->name), vl = str_len(c->value);
        uint32_t need = nl + 1 + vl + (a ? 2 : 0); /* "name=value"; sep */
        if (len + need + 1 > cap)
            break;
        if (a) {
            out[len++] = ';';
            out[len++] = ' ';
        }
        for (b = 0; b < nl; ++b)
            out[len++] = c->name[b];
        out[len++] = '=';
        for (b = 0; b < vl; ++b)
            out[len++] = c->value[b];
    }
    out[len] = 0;
    return len;
}

int zd_cookiejar_get(const struct zd_cookiejar *j, const char *name,
                     const char *domain, struct zd_cookie *out) {
    int slot;
    if (!j || !name || !domain || !out)
        return -ZD_EINVAL;
    slot = find_slot((struct zd_cookiejar *)j, name, domain);
    if (slot < 0)
        return -ZD_ENOENT;
    *out = j->cookies[slot];
    return 0;
}

int zd_cookiejar_delete(struct zd_cookiejar *j, const char *name,
                        const char *domain) {
    int slot;
    if (!j || !name || !domain)
        return -ZD_EINVAL;
    slot = find_slot(j, name, domain);
    if (slot < 0)
        return -ZD_ENOENT;
    j->cookies[slot].used = 0;
    j->used--;
    return 0;
}

uint32_t zd_cookiejar_clear(struct zd_cookiejar *j) {
    uint32_t i, n = 0;
    if (!j)
        return 0;
    for (i = 0; i < ZD_COOKIE_MAX; ++i) {
        if (j->cookies[i].used) {
            j->cookies[i].used = 0;
            ++n;
        }
    }
    j->used = 0;
    return n;
}

uint32_t zd_cookiejar_sweep(struct zd_cookiejar *j, uint64_t now_ms) {
    uint32_t i, n = 0;
    if (!j)
        return 0;
    for (i = 0; i < ZD_COOKIE_MAX; ++i) {
        struct zd_cookie *c = &j->cookies[i];
        if (c->used && c->expires_ms != 0 && c->expires_ms <= now_ms) {
            c->used = 0;
            j->used--;
            ++n;
        }
    }
    j->expired += n;
    return n;
}

uint32_t zd_cookiejar_count(const struct zd_cookiejar *j) {
    return j ? j->used : 0;
}

void zd_cookiejar_set_private(struct zd_cookiejar *j, uint8_t on) {
    uint32_t i;
    if (!j)
        return;
    j->private_mode = on ? 1 : 0;
    if (j->private_mode) {
        for (i = 0; i < ZD_COOKIE_MAX; ++i)
            j->cookies[i].used = 0;
        j->used = 0;
    }
}
