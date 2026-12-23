/* zwbrowser_net.h — transport layer for ZeroBrowser: TCP sockets (WinSock
 * or POSIX) + TLS 1.3 (in-tree ztls13) presented as the zd_webhttp
 * connect/read/write/close/resolve hooks.  Shared by the Win32 GUI
 * browser and the Linux live-fetch test so the exact code path that
 * shipped in the .exe is exercised against real sites.
 */
#ifndef ZWB_NET_H
#define ZWB_NET_H
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <stdio.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
typedef SOCKET zwb_sock_t;
#define ZWB_INVALID_SOCK INVALID_SOCKET
#else
#include <sys/types.h>
#include <sys/time.h>
#include <sys/socket.h>
#include <netdb.h>
#include <unistd.h>
#include <errno.h>
#include <arpa/inet.h>
typedef int zwb_sock_t;
#define ZWB_INVALID_SOCK (-1)
#endif

#include "zeroos/desktop/ztls13.h"
#include "zeroos/desktop/webhttp.h"

#define ZWB_CONNS ZD_WEBHTTP_CONN_SLOTS
#define ZWB_RAW_CAP 20480u  /* one TLS record + slack */
#define ZWB_PT_CAP 16640u   /* 16384 plaintext + inner type + padding */

struct zwb_conn {
    zwb_sock_t s;
    int used;
    int tls;                     /* 1 = TLS active */
    struct ztls13_conn tc;       /* ~45KB, must not move after init */
    uint8_t raw[ZWB_RAW_CAP];    /* encrypted record staging */
    uint32_t raw_len;            /* bytes staged */
    uint32_t raw_off;            /* consumed prefix */
    uint8_t pt[ZWB_PT_CAP];      /* decrypted app data */
    uint32_t pt_len, pt_off;
};

struct zwb_net {
    struct zwb_conn c[ZWB_CONNS];
    const uint8_t *ca_pool;
    uint32_t ca_len;
    int verbose;                 /* print transport trace to stderr */
};

static void zwb_net_init(struct zwb_net *n, const uint8_t *ca, uint32_t ca_len) {
    memset(n, 0, sizeof(*n));
    n->ca_pool = ca;
    n->ca_len = ca_len;
#ifdef _WIN32
    {
        WSADATA wsa;
        WSAStartup(MAKEWORD(2, 2), &wsa);
    }
#endif
}

static void zwb_sock_close(zwb_sock_t s) {
#ifdef _WIN32
    closesocket(s);
#else
    close(s);
#endif
}

static int zwb_sendall(zwb_sock_t s, const uint8_t *p, uint32_t n) {
    uint32_t off = 0;
    while (off < n) {
        int k;
#ifdef _WIN32
        k = send(s, (const char *)p + off, (int)(n - off), 0);
#else
        k = (int)send(s, p + off, n - off, 0);
#endif
        if (k <= 0)
            return -1;
        off += (uint32_t)k;
    }
    return 0;
}

/* blocking recv with timeout; returns bytes, 0 on close, <0 error */
static int zwb_recv(zwb_sock_t s, uint8_t *p, uint32_t n) {
#ifdef _WIN32
    int k = recv(s, (char *)p, (int)n, 0);
#else
    int k = (int)recv(s, p, n, 0);
#endif
    return k;
}

static void zwb_set_timeout(zwb_sock_t s, int seconds) {
#ifdef _WIN32
    DWORD ms = (DWORD)seconds * 1000u;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char *)&ms, sizeof(ms));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char *)&ms, sizeof(ms));
#else
    struct timeval tv;
    tv.tv_sec = seconds;
    tv.tv_usec = 0;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
#endif
}

/* host string -> first IPv4 in network byte order; 0 on success */
static int zwb_resolve_ip(const char *host, uint32_t *addr_out) {
    struct addrinfo hints, *res = NULL, *it;
    int ok = -1;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host, NULL, &hints, &res) != 0 || !res)
        return -1;
    for (it = res; it; it = it->ai_next) {
        if (it->ai_family == AF_INET) {
            *addr_out = ((struct sockaddr_in *)it->ai_addr)->sin_addr.s_addr;
            ok = 0;
            break;
        }
    }
    freeaddrinfo(res);
    return ok;
}

static int zwb_tcp_connect(const char *host, uint16_t port, zwb_sock_t *out) {
    struct addrinfo hints, *res = NULL, *it;
    char portstr[8];
    zwb_sock_t s = ZWB_INVALID_SOCK;
    int ok = -1;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    snprintf(portstr, sizeof(portstr), "%u", (unsigned)port);
    if (getaddrinfo(host, portstr, &hints, &res) != 0 || !res)
        return -1;
    for (it = res; it; it = it->ai_next) {
        s = socket(it->ai_family, it->ai_socktype, it->ai_protocol);
        if (s == ZWB_INVALID_SOCK)
            continue;
        zwb_set_timeout(s, 30);
        if (connect(s, it->ai_addr, (int)it->ai_addrlen) == 0) {
            ok = 0;
            break;
        }
        zwb_sock_close(s);
        s = ZWB_INVALID_SOCK;
    }
    freeaddrinfo(res);
    if (ok == 0)
        *out = s;
    return ok;
}

/* fill staging until it holds a complete record; returns record len, 0 EOF, <0 */
static int zwb_next_record(struct zwb_conn *c) {
    for (;;) {
        int r = ztls13_record_len(c->raw + c->raw_off,
                                  c->raw_len - c->raw_off);
        if (r > 0)
            return r;
        if (r < 0)
            return -1;
        /* compact */
        if (c->raw_off > 0) {
            memmove(c->raw, c->raw + c->raw_off, c->raw_len - c->raw_off);
            c->raw_len -= c->raw_off;
            c->raw_off = 0;
        }
        if (c->raw_len >= ZWB_RAW_CAP)
            return -1;
        {
            int k = zwb_recv(c->s, c->raw + c->raw_len,
                             ZWB_RAW_CAP - c->raw_len);
            if (k <= 0)
                return k < 0 ? -1 : 0;
            c->raw_len += (uint32_t)k;
        }
    }
}

static void zwb_entropy64(uint8_t ent[64]) {
    uint32_t t = (uint32_t)time(NULL);
#ifdef _WIN32
    {
        HMODULE adv = LoadLibraryA("advapi32.dll");
        if (adv) {
            BOOLEAN(WINAPI *gen)(void *, ULONG) =
                (BOOLEAN(WINAPI *)(void *, ULONG))GetProcAddress(adv, "SystemFunction036");
            if (gen && gen(ent, 64))
                return;
        }
        {
            LARGE_INTEGER c;
            uint32_t i;
            for (i = 0; i < 16; ++i) {
                QueryPerformanceCounter(&c);
                ent[i * 4] ^= (uint8_t)(c.LowPart);
                ent[i * 4 + 1] ^= (uint8_t)(c.LowPart >> 8);
                ent[i * 4 + 2] ^= (uint8_t)(c.HighPart);
                ent[i * 4 + 3] ^= (uint8_t)(t >> (i % 24));
            }
        }
    }
#else
    {
        FILE *f = fopen("/dev/urandom", "rb");
        if (f) {
            if (fread(ent, 1, 64, f) == 64) {
                fclose(f);
                return;
            }
            fclose(f);
        }
        {
            uint32_t i;
            for (i = 0; i < 64; ++i)
                ent[i] = (uint8_t)(t + i * 7919u);
        }
    }
#endif
    (void)t;
}

/* TLS 1.3 client handshake over c->s.  0 on success. */
static int zwb_tls_handshake(struct zwb_net *n, struct zwb_conn *c,
                             const char *host) {
    uint8_t ent[64], hello[2048], out[4096];
    int k, guard = 0;
    zwb_entropy64(ent);
    if (ztls13_client_init(&c->tc, host, n->ca_pool, n->ca_len,
                           (uint32_t)time(NULL), ent) != 0)
        return -1;
    k = ztls13_client_hello(&c->tc, hello, sizeof(hello));
    if (n->verbose) fprintf(stderr, "[tls] client_hello -> %d\n", k);
    if (k <= 0 || zwb_sendall(c->s, hello, (uint32_t)k) != 0)
        return -1;
    while (ztls13_state(&c->tc) != ZTLS13_CONNECTED) {
        int total;
        if (n->verbose) fprintf(stderr, "[tls] state=%d raw_staged=%u\n",
                                ztls13_state(&c->tc), c->raw_len - c->raw_off);
        if (ztls13_state(&c->tc) == ZTLS13_FAILED || ++guard > 200)
            return -1;
        total = zwb_next_record(c);
        if (total <= 0)
            return -1;
        k = ztls13_handshake_record(&c->tc, c->raw + c->raw_off,
                                    (uint32_t)total, out, sizeof(out));
        if (n->verbose) fprintf(stderr, "[tls] hs_record len=%d -> %d (state now %d)\n",
                                total, k, ztls13_state(&c->tc));
        if (k < 0)
            return -1;
        if (k > 0 && zwb_sendall(c->s, out, (uint32_t)k) != 0)
            return -1;
        c->raw_off += (uint32_t)total;
    }
    return 0;
}

/* ---- zd_webhttp hooks ------------------------------------------------ */

static int zwb_connect_impl(void *ctx, const char *host, uint16_t port,
                           int want_tls) {
    struct zwb_net *n = (struct zwb_net *)ctx;
    int i;
    for (i = 0; i < ZWB_CONNS; ++i) {
        if (!n->c[i].used)
            break;
    }
    if (i == ZWB_CONNS)
        return -1;
    {
        struct zwb_conn *c = &n->c[i];
        memset(c, 0, sizeof(*c));
        if (zwb_tcp_connect(host, port, &c->s) != 0) {
            if (n->verbose) fprintf(stderr, "[net] tcp connect %s:%u FAILED\n", host, (unsigned)port);
            return -1;
        }
        if (n->verbose) fprintf(stderr, "[net] tcp connected %s:%u\n", host, (unsigned)port);
        c->used = 1;
        if (want_tls) {
            if (zwb_tls_handshake(n, c, host) != 0) {
                if (n->verbose) fprintf(stderr, "[net] TLS handshake %s FAILED (state %d)\n", host, c->tc.state);
                zwb_sock_close(c->s);
                c->used = 0;
                return -1;
            }
            if (n->verbose) fprintf(stderr, "[net] TLS OK %s\n", host);
            c->tls = 1;
        }
        return i;
    }
}

static int zwb_http_connect(void *ctx, const char *host, uint16_t port) {
    return zwb_connect_impl(ctx, host, port, port == 443);
}

/* scheme-aware connect: TLS follows the URL scheme, so https works on
 * any port (local test servers, mirrors) and http://host:443 stays
 * plain */
static int zwb_http_connect_ex(void *ctx, const char *host, uint16_t port,
                               int https) {
    return zwb_connect_impl(ctx, host, port, https);
}

static int zwb_http_read(void *ctx, int conn, void *buf, uint32_t cap) {
    struct zwb_net *n = (struct zwb_net *)ctx;
    struct zwb_conn *c;
    if (conn < 0 || conn >= ZWB_CONNS || !n->c[conn].used)
        return -1;
    c = &n->c[conn];
    if (!c->tls) {
        int k = zwb_recv(c->s, (uint8_t *)buf, cap);
        if (n->verbose) fprintf(stderr, "[rd] plain recv -> %d\n", k);
        if (k == 0)
            return -ZD_ENOENT; /* orderly EOF */
        return k < 0 ? -1 : k;
    }
    /* serve decrypted plaintext first */
    if (c->pt_off < c->pt_len) {
        uint32_t n2 = c->pt_len - c->pt_off;
        if (n2 > cap)
            n2 = cap;
        memcpy(buf, c->pt + c->pt_off, n2);
        c->pt_off += n2;
        return (int)n2;
    }
    for (;;) {
        int total = zwb_next_record(c);
        uint8_t type;
        int k;
        if (n->verbose) fprintf(stderr, "[rd] next_record -> %d (staged %u)\n", total, c->raw_len - c->raw_off);
        if (total <= 0)
            return total < 0 ? -1 : -ZD_ENOENT; /* 0 = server closed */
        type = c->raw[c->raw_off];
        if (type == 21) { /* alert */
            /* close_notify => clean EOF; anything else = error */
            uint8_t d0 = c->raw_off + 5 < c->raw_len ? c->raw[c->raw_off + 5] : 0;
            c->raw_off += (uint32_t)total;
            return d0 == 1 /* warning? close_notify is level=1? handled below */
                       ? 0 : -1;
        }
        if (type == 20) { /* CCS: skip */
            c->raw_off += (uint32_t)total;
            continue;
        }
        if (type != 23 && type != 22) { /* unknown record type */
            return -1;
        }
        if (type == 22) { /* post-handshake handshake (NewSessionTicket) */
            c->raw_off += (uint32_t)total;
            continue;
        }
        k = ztls13_read(&c->tc, c->raw + c->raw_off, (uint32_t)total,
                        c->pt, ZWB_PT_CAP, &type);
        c->raw_off += (uint32_t)total;
        if (n->verbose) fprintf(stderr, "[rd] decrypt -> %d inner=%d\n", k, type);
        if (k < 0)
            return -1;
        if (type == 21) { /* decrypted alert (TLS1.3 alerts are encrypted) */
            if (k >= 2 && c->pt[0] == 1 && c->pt[1] == 0)
                return 0; /* close_notify -> EOF */
            return -1;
        }
        if (type != 23) /* CCS / NewSessionTicket / other: skip */
            continue;
        if (k == 0)
            continue; /* empty app record */
        if (n->verbose) { uint32_t di; fprintf(stderr, "[rd] pt: "); for (di = 0; di < (uint32_t)k && di < 160; ++di) fputc(c->pt[di] >= 32 && c->pt[di] < 127 ? c->pt[di] : '.', stderr); fprintf(stderr, "\n"); }
        c->pt_len = (uint32_t)k;
        c->pt_off = 0;
        {
            uint32_t n2 = c->pt_len;
            if (n2 > cap)
                n2 = cap;
            memcpy(buf, c->pt, n2);
            c->pt_off = n2;
            return (int)n2;
        }
    }
}

static int zwb_http_write(void *ctx, int conn, const void *buf, uint32_t len) {
    struct zwb_net *n = (struct zwb_net *)ctx;
    struct zwb_conn *c;
    if (conn < 0 || conn >= ZWB_CONNS || !n->c[conn].used)
        return -1;
    c = &n->c[conn];
    if (!c->tls)
        return zwb_sendall(c->s, (const uint8_t *)buf, len) == 0 ? (int)len : -1;
    {
        uint8_t rec[ZWB_RAW_CAP];
        int k = ztls13_write(&c->tc, (const uint8_t *)buf, len, rec,
                             sizeof(rec));
        if (n->verbose) fprintf(stderr, "[wr] tls write pt=%u -> rec=%d\n", len, k);
        if (k < 0)
            return -1;
        if (zwb_sendall(c->s, rec, (uint32_t)k) != 0)
            return -1;
        return (int)len;
    }
}

static void zwb_http_close(void *ctx, int conn) {
    struct zwb_net *n = (struct zwb_net *)ctx;
    struct zwb_conn *c;
    if (conn < 0 || conn >= ZWB_CONNS || !n->c[conn].used)
        return;
    c = &n->c[conn];
    if (c->tls) {
        /* best-effort close_notify */
        uint8_t rec[256], inner[2] = { 1, 0 };
        int k = ztls13_write(&c->tc, inner, 2, rec, sizeof(rec));
        if (k > 0)
            zwb_sendall(c->s, rec, (uint32_t)k);
    }
    zwb_sock_close(c->s);
    memset(c, 0, sizeof(*c));
}

static int zwb_http_resolve(void *ctx, const char *host, uint32_t *addr_out) {
    (void)ctx;
    return zwb_resolve_ip(host, addr_out);
}

#endif /* ZWB_NET_H */
