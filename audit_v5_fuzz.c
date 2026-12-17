/* V5 host fuzz harness: pure parsers under ASan+UBSan.
 * Deterministic xorshift64 PRNG, seed-corpus mutation, invariant checks.
 * Report-only audit tool — lives outside the repo tree. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zeroos/desktop/url.h"      /* -Iuserspace/desktop/include */
#include "net_arp.h"                 /* -Ikernel */
#include "dhcp_core.h"
#include "dns_core.h"
#include "zeroos/compat/pe.h"        /* -Iuserspace/compat/include */
#include "kernel/storage/gpt.c"      /* static gpt_parse_entries visible in this TU */

static uint64_t rng_state = 0x9E3779B97F4A7C15ULL;
static uint64_t rnd(void) {
    uint64_t x = rng_state;
    x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    return rng_state = x;
}
static uint32_t rnd_below(uint32_t n) { return n ? (uint32_t)(rnd() % n) : 0; }

static unsigned long checks = 0, rejects = 0, accepts = 0;
#define CHECK(cond, msg) do { ++checks; if (!(cond)) { \
    fprintf(stderr, "INVARIANT FAIL: %s (%s:%d)\n", msg, __FILE__, __LINE__); \
    exit(1); } } while (0)

/* ---------------- url ---------------- */
static void fuzz_url(void) {
    static const char *seeds[] = {
        "http://example.com/path?a=1#f", "https://x.io:8080/", "about:blank",
        "javascript:alert(1)", "data:text/html,x", "http://user@h/",
        "http://[::1]:80/", "http://a b/", "http://h/\x01", "http://%",
        "http://h:99999/", "http://", "http:///p", "https://",
        "HTTP://HOST/", "http://xn--80ak6aa92e.com/", "http://../x",
        "http://h/%zz", "http://h/%41%42", "http://h/?", "http://h/#",
    };
    char buf[4096];
    struct zd_url out;
    for (size_t s = 0; s < sizeof seeds / sizeof seeds[0]; ++s) {
        int rc = zd_url_parse(seeds[s], &out);
        CHECK(rc == 0 || rc == -22, "url seed rc");
        /* Known finding D-38: success leaves reject_reason==ZD_URL_R_NULL(1)
         * instead of ZD_URL_OK_REJECT(0). Allow {0,1}; anything else is new. */
        if (rc == 0) CHECK(out.reject_reason == 0 || out.reject_reason == 1,
                           "url ok reason");
        else CHECK(out.reject_reason >= 1 && out.reject_reason <= 8, "url reject enum");
        /* mutation passes over each seed */
        for (int iter = 0; iter < 4000; ++iter) {
            size_t n = strlen(seeds[s]);
            memcpy(buf, seeds[s], n + 1);
            uint32_t muts = 1 + rnd_below(6);
            for (uint32_t m = 0; m < muts && n; ++m)
                buf[rnd_below((uint32_t)n)] = (char)(rnd() & 0xFF);
            rc = zd_url_parse(buf, &out);
            CHECK(rc == 0 || rc == -22, "url mut rc");
            if (rc == 0) {
                ++accepts;
                CHECK(strlen(out.host) <= ZD_URL_HOST_MAX, "url host len");
                CHECK(out.port <= 65535, "url port range");
                CHECK(out.is_secure == 0 || out.is_secure == 1, "url secure flag");
                CHECK(out.scheme >= 1 && out.scheme <= 3, "url scheme enum");
                for (const char *p = out.host; *p; ++p)
                    CHECK((unsigned char)*p >= 0x20 && (unsigned char)*p != 0x7f,
                          "url host control chars");
                CHECK(out.path[0] == '/' || out.path[0] == '\0', "url path lead");
            } else {
                ++rejects;
                CHECK(out.reject_reason >= 1 && out.reject_reason <= 8, "url mut reason");
            }
        }
    }
    /* pure-random buffers (NUL-terminated) */
    for (int iter = 0; iter < 120000; ++iter) {
        uint32_t n = rnd_below(3000);
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t k = rnd_below(10);
            buf[i] = (char)(k < 7 ? 0x20 + rnd_below(0x5F)          /* printable */
                        : k < 8 ? "\r\n\t\x01\x7f"[rnd_below(5)]    /* ctrl */
                               : (char)(rnd() & 0xFF));             /* binary */
        }
        buf[n] = 0;
        int rc = zd_url_parse(buf, &out);
        CHECK(rc == 0 || rc == -22, "url rand rc");
        if (rc == 0) {
            ++accepts;
            CHECK(strlen(out.host) <= ZD_URL_HOST_MAX, "url rand host");
            CHECK(out.port <= 65535, "url rand port");
        } else {
            ++rejects;
            CHECK(out.reject_reason >= 1 && out.reject_reason <= 8, "url rand reason");
        }
    }
}

/* ---------------- arp ---------------- */
static void fuzz_arp(void) {
    uint8_t buf[256];
    struct net_arp_ipv4 out;
    uint8_t req[NET_ARP_ETHERNET_FRAME_SIZE];
    /* round-trip: build then parse */
    {
        uint8_t src[6] = {2,3,4,5,6,7};
        int built = net_arp_build_request(src, 0x0A000001U, 0x0A000002U, req);
        CHECK(built == NET_ARP_ETHERNET_FRAME_SIZE, "arp build size");
        CHECK(net_arp_parse_ipv4(req, (uint32_t)built, &out) == 0, "arp roundtrip");
        CHECK(out.operation == NET_ARP_REQUEST, "arp rt op");
        built = net_arp_build_reply(src, 0x0A000001U, req + 6, 0x0A000002U, req);
        CHECK(built > 0 && net_arp_parse_ipv4(req, (uint32_t)built, &out) == 0,
              "arp reply roundtrip");
        CHECK(out.operation == NET_ARP_REPLY, "arp rt reply op");
    }
    for (int iter = 0; iter < 200000; ++iter) {
        uint32_t n = rnd_below(128);
        for (uint32_t i = 0; i < n; ++i) buf[i] = (uint8_t)rnd();
        /* bias toward valid frames: build a real one, then mutate it */
        if (rnd_below(2) == 0) {
            static const uint8_t smac[6] = {0x02,1,2,3,4,5};
            static const uint8_t tmac[6] = {0x02,9,8,7,6,5};
            uint8_t valid[NET_ARP_ETHERNET_FRAME_SIZE];
            int built = (rnd_below(2) == 0)
                ? net_arp_build_request(smac, 0x0A000001U, 0x0A0000FEU, valid)
                : net_arp_build_reply(smac, 0x0A000001U, tmac, 0x0A0000FEU, valid);
            if (built > 0) {
                memcpy(buf, valid, (size_t)built);
                n = (uint32_t)built;
                uint32_t muts = rnd_below(5);
                for (uint32_t m = 0; m < muts; ++m)
                    buf[rnd_below(n)] = (uint8_t)rnd();
            }
        }
        int rc = net_arp_parse_ipv4(buf, n, &out);
        CHECK(rc == 0 || rc != 0, "arp rc always"); /* no crash = pass */
        if (rc == 0) {
            ++accepts;
            CHECK(out.operation == 1 || out.operation == 2, "arp op range");
        } else ++rejects;
    }
}

/* ---------------- dhcp ---------------- */
static void fuzz_dhcp(void) {
    uint8_t buf[1024];
    struct dhcp_view out;
    /* valid OFFER seed */
    uint8_t offer[300];
    memset(offer, 0, sizeof offer);
    offer[0] = 2; offer[1] = 1; offer[2] = 6;
    offer[236] = 0x63; offer[237] = 0x82; offer[238] = 0x53; offer[239] = 0x63;
    offer[240] = 53; offer[241] = 1; offer[242] = 2;      /* msg type OFFER */
    offer[243] = 54; offer[244] = 4; offer[245] = 10; offer[248] = 1; /* server id */
    offer[249] = 51; offer[250] = 4; offer[251] = 0; offer[252] = 0; offer[253] = 1; offer[254] = 0x68;
    offer[255] = 255;
    CHECK(dhcp_parse(offer, 256, &out) == 0, "dhcp seed parse");
    CHECK(out.message_type == 2, "dhcp seed type");
    for (int iter = 0; iter < 60000; ++iter) {
        /* structured: header + random options */
        uint32_t n = 240 + rnd_below(300);
        for (uint32_t i = 0; i < n; ++i) buf[i] = (uint8_t)rnd();
        buf[2] = 1 + rnd_below(6);                 /* hlen sane-ish */
        buf[236] = 0x63; buf[237] = 0x82; buf[238] = 0x53; buf[239] = 0x63;
        /* random options region with occasional valid framing */
        uint32_t i = 240;
        while (i + 2 < n) {
            if (rnd_below(4) == 0) { buf[i] = 255; break; }
            buf[i] = (uint8_t)rnd();
            if (buf[i] == 0) { ++i; continue; }
            buf[i + 1] = (uint8_t)rnd_below(64);
            if (i + 2 + buf[i + 1] > n) { buf[i + 1] = (uint8_t)(n - i - 2); }
            i += 2 + buf[i + 1];
        }
        int rc = dhcp_parse(buf, n, &out);
        if (rc == 0) {
            ++accepts;
            CHECK(out.client_hardware == buf + 28, "dhcp hw ptr in-packet");
            CHECK(out.hardware_length <= 16, "dhcp hlen");
        } else ++rejects;
        /* raw random too */
        uint32_t m = rnd_below(600);
        for (uint32_t k = 0; k < m; ++k) buf[k] = (uint8_t)rnd();
        rc = dhcp_parse(buf, m, &out);
        if (rc == 0) { ++accepts; CHECK(out.client_hardware == buf + 28, "dhcp hw ptr raw"); }
        else ++rejects;
    }
}

/* ---------------- dns ---------------- */
static void fuzz_dns(void) {
    uint8_t buf[1024];
    struct dns_summary out;
    for (int iter = 0; iter < 200000; ++iter) {
        uint32_t n = rnd_below(600);
        for (uint32_t i = 0; i < n; ++i) buf[i] = (uint8_t)rnd();
        /* bias header counts small so parser walks records */
        if (n >= 12 && rnd_below(2) == 0) {
            buf[4] = 0; buf[5] = (uint8_t)rnd_below(4);   /* qd */
            buf[6] = 0; buf[7] = (uint8_t)rnd_below(8);   /* an */
            buf[8] = 0; buf[9] = 0;
            buf[10] = 0; buf[11] = 0;
        }
        int rc = dns_validate_message(buf, n, &out);
        if (rc == 0) {
            ++accepts;
            CHECK((uint32_t)out.questions + out.answers + out.authorities +
                  out.additional <= DNS_RECORD_MAX, "dns counts bound");
            CHECK(out.rcode <= 15, "dns rcode");
        } else ++rejects;
    }
    /* valid response seed: 1 question + 1 answer, then mutate */
    {
        uint8_t good[64];
        uint32_t k = 0;
        good[k++] = 0x12; good[k++] = 0x34;      /* id */
        good[k++] = 0x81; good[k++] = 0x80;      /* response, no error */
        good[k++] = 0; good[k++] = 1;            /* qd=1 */
        good[k++] = 0; good[k++] = 1;            /* an=1 */
        good[k++] = 0; good[k++] = 0;            /* ns=0 */
        good[k++] = 0; good[k++] = 0;            /* ar=0 */
        /* Q: a.com A IN */
        good[k++] = 1; good[k++] = 'a';
        good[k++] = 3; good[k++] = 'c'; good[k++] = 'o'; good[k++] = 'm';
        good[k++] = 0;
        good[k++] = 0; good[k++] = 1; good[k++] = 0; good[k++] = 1;
        /* A: pointer to 12, A IN ttl60 rdata 1.2.3.4 */
        good[k++] = 0xC0; good[k++] = 12;
        good[k++] = 0; good[k++] = 1; good[k++] = 0; good[k++] = 1;
        good[k++] = 0; good[k++] = 0; good[k++] = 0; good[k++] = 60;
        good[k++] = 0; good[k++] = 4;
        good[k++] = 1; good[k++] = 2; good[k++] = 3; good[k++] = 4;
        CHECK(dns_validate_message(good, k, &out) == 0, "dns valid seed");
        CHECK(out.questions == 1 && out.answers == 1, "dns seed counts");
        for (int iter = 0; iter < 60000; ++iter) {
            uint8_t m[64];
            memcpy(m, good, k);
            uint32_t muts = 1 + rnd_below(4);
            for (uint32_t u = 0; u < muts; ++u) m[rnd_below(k)] = (uint8_t)rnd();
            if (dns_validate_message(m, k, &out) == 0) {
                ++accepts;
                CHECK((uint32_t)out.questions + out.answers + out.authorities +
                      out.additional <= DNS_RECORD_MAX, "dns mut counts");
            } else ++rejects;
        }
    }
    /* pointer-loop seeds (must reject, never hang) */
    uint8_t loop[16] = {0,1, 0x81,0x80, 0,1, 0,0, 0,0, 0,0,
                        0xC0, 0x0C, 0,1}; /* name at 12 points to itself */
    CHECK(dns_validate_message(loop, sizeof loop, &out) != 0, "dns self-loop reject");
    uint8_t loop2[20] = {0,1, 0x81,0x80, 0,1, 0,0, 0,0, 0,0,
                         0xC0, 0x10, 0,1, 0xC0, 0x0C}; /* two-node cycle */
    CHECK(dns_validate_message(loop2, sizeof loop2, &out) != 0, "dns cycle reject");
}

/* ---------------- PE ---------------- */
static void fuzz_pe(void) {
    /* minimal MZ + PE x86-64 image that actually validates (ZPE_OK): */
    static uint8_t base[1024];
    memset(base, 0, sizeof base);
    base[0] = 'M'; base[1] = 'Z';
    base[0x3C] = 0x80;                     /* e_lfanew = 128 */
    base[0x80] = 'P'; base[0x81] = 'E';
    base[0x84] = 0x64; base[0x85] = 0x86;   /* machine x86-64 */
    base[0x86] = 1;                        /* nsections = 1 */
    base[0x94] = 0xF0;                     /* SizeOfOptionalHeader = 240 (pe+20) */
    base[0x98] = 0x0B; base[0x99] = 0x02;  /* magic PE32+ */
    base[0xA8] = 0x00; base[0xA9] = 0x10;  /* entry rva 0x1000 */
    base[0xD0] = 0x00; base[0xD1] = 0x30;  /* SizeOfImage 0x3000 */
    base[0xD4] = 0x00; base[0xD5] = 0x02;  /* SizeOfHeaders 0x200 */
    /* section table at opt_off+opt_size = 0x188: vsize/vaddr/rawsize/rawptr */
    base[0x190] = 0x00; base[0x191] = 0x10;   /* virtual_size 0x1000 */
    base[0x194] = 0x00; base[0x195] = 0x10;   /* virtual_address 0x1000 */
    base[0x198] = 0x00; base[0x199] = 0x02;   /* raw_size 0x200 */
    base[0x19C] = 0x00; base[0x19D] = 0x02;   /* raw_offset 0x200 */
    struct zpe_info info;
    int rc;
    rc = zpe_validate(base, sizeof base, &info);
    if (rc != ZPE_OK) {
        fprintf(stderr, "pe seed rc=%d (%s)\n", rc, zpe_result_str(rc));
        exit(1);
    }
    CHECK(info.section_count == 1 && info.file_size == sizeof base, "pe seed info");
    uint8_t buf[4096];
    for (int iter = 0; iter < 200000; ++iter) {
        uint32_t n = 64 + rnd_below(2000);
        memcpy(buf, base, n < sizeof base ? n : sizeof base);
        if (n > sizeof base) memset(buf + sizeof base, 0, n - sizeof base);
        uint32_t muts = 1 + rnd_below(10);
        for (uint32_t m = 0; m < muts; ++m) buf[rnd_below(n)] = (uint8_t)rnd();
        rc = zpe_validate(buf, n, &info);
        CHECK(rc >= ZPE_BAD_LAYOUT && rc <= ZPE_OK, "pe rc enum");
        if (rc == ZPE_OK) {
            ++accepts;
            CHECK(info.file_size == n, "pe file_size echo");
            CHECK(info.section_count <= 96, "pe section bound"); /* PE max 96 */
        } else ++rejects;
        /* fully random */
        uint32_t m2 = rnd_below(300);
        for (uint32_t k = 0; k < m2; ++k) buf[k] = (uint8_t)rnd();
        rc = zpe_validate(buf, m2, &info);
        CHECK(rc >= ZPE_BAD_LAYOUT && rc <= ZPE_OK, "pe rand rc enum");
    }
}

/* ---------------- gpt entries ---------------- */
static void fuzz_gpt(void) {
    static uint8_t entries[256U * 1024U];
    static uint8_t header[512];
    struct gpt_result res;
    for (int iter = 0; iter < 200000; ++iter) {
        uint32_t count = rnd_below(257);               /* 0..256 */
        uint32_t sizes[] = {128, 256, 512, 1024};
        uint32_t esz = sizes[rnd_below(4)];
        if (count == 0) count = 1 + rnd_below(256);    /* parse handles 0 too; mix */
        uint32_t ebytes = count * esz;                 /* <= 256*1024 */
        for (uint32_t i = 0; i < ebytes; ++i) entries[i] = (uint8_t)rnd();
        if (rnd_below(2)) memset(entries, 0, ebytes);  /* sparse tables */
        memset(header, 0, sizeof header);
        /* usable range: make it generous so range checks pass more often */
        uint64_t first = 2 + rnd_below(100);
        uint64_t last = first + 1000 + rnd_below(1000000);
        if (rnd_below(4) == 0) { first = rnd(); last = rnd(); } /* chaos range */
        for (int b = 0; b < 8; ++b) {
            header[40 + b] = (uint8_t)(first >> (8 * b));
            header[48 + b] = (uint8_t)(last >> (8 * b));
            header[80 + b % 4 == b ? 0 : 0] = 0; /* keep simple */
        }
        for (int b = 0; b < 4; ++b) {
            header[80 + b] = (uint8_t)(count >> (8 * b));
            header[84 + b] = (uint8_t)(esz >> (8 * b));
        }
        int rc = gpt_parse_entries(header, entries, &res);
        if (rc == GPT_OK) {
            ++accepts;
            CHECK(res.partition_count <= GPT_MAX_PARTITIONS, "gpt part bound");
            CHECK(res.partition_count <= count, "gpt count bound");
            /* no overlaps among accepted partitions */
            for (uint32_t a = 0; a < res.partition_count; ++a)
                for (uint32_t b = a + 1; b < res.partition_count; ++b) {
                    const struct gpt_partition *p = &res.partitions[a];
                    const struct gpt_partition *q = &res.partitions[b];
                    CHECK(p->last_lba < q->first_lba || q->last_lba < p->first_lba,
                          "gpt overlap");
                    CHECK(memcmp(p->unique_guid, q->unique_guid, 16) != 0,
                          "gpt guid unique");
                }
        } else {
            ++rejects;
            /* GPT errors are positive enums (GPT_OK=0, GPT_ERR_* 1..16). */
            CHECK(rc >= 1 && rc <= GPT_ERR_DISK_GUID_MISMATCH, "gpt err enum");
        }
    }
}

int main(void) {
    fuzz_url();
    printf("url    : ok (acc=%lu rej=%lu checks=%lu)\n", accepts, rejects, checks);
    accepts = rejects = 0;
    fuzz_arp();
    printf("arp    : ok (acc=%lu rej=%lu checks=%lu)\n", accepts, rejects, checks);
    accepts = rejects = 0;
    fuzz_dhcp();
    printf("dhcp   : ok (acc=%lu rej=%lu checks=%lu)\n", accepts, rejects, checks);
    accepts = rejects = 0;
    fuzz_dns();
    printf("dns    : ok (acc=%lu rej=%lu checks=%lu)\n", accepts, rejects, checks);
    accepts = rejects = 0;
    fuzz_pe();
    printf("pe     : ok (acc=%lu rej=%lu checks=%lu)\n", accepts, rejects, checks);
    accepts = rejects = 0;
    fuzz_gpt();
    printf("gpt    : ok (acc=%lu rej=%lu checks=%lu)\n", accepts, rejects, checks);
    printf("ALL PARSER FUZZ PASSED\n");
    return 0;
}
