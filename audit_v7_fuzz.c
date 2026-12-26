/* V7 fuzz harness: terminal byte-stream state machine, formula parser,
 * NLP utterance parser. ASan+UBSan. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#include "zeroos/desktop/term.h"      /* -Iuserspace/desktop/include */
#include "zeroos/desktop/formula.h"
#include "zeroos/desktop/nlp.h"

static uint64_t rng = 0x0BADC0DE12345678ULL;
static uint64_t rnd(void) {
    uint64_t x = rng; x ^= x << 13; x ^= x >> 7; x ^= x << 17;
    return rng = x;
}
static uint32_t rb(uint32_t n) { return n ? (uint32_t)(rnd() % n) : 0; }

static unsigned long acc = 0, rej = 0, chk = 0;
#define CHECK(c, m) do { ++chk; if (!(c)) { \
    fprintf(stderr, "FAIL: %s (line %d)\n", m, __LINE__); exit(1); } } while (0)

/* ---------------- zd_term_write ---------------- */
static void fuzz_term(void) {
    static struct zd_term t;
    static const uint8_t seeds[][24] = {
        "hello\r\nworld\t!",
        "\x1b[2J\x1b[Hhome",
        "\x1b[1;31mred\x1b[0m reset",
        "\x1b[999;999Hclamped",
        "\x1b[5A\x1b[3Bmoves",
        "\x1b]0;title\x07osc",
        "\x1b]0;t\x1b\\osc-st",
        "\xE2\x82\xAC euro utf8",        /* 3-byte */
        "\xF0\x9F\x98\x80 emoji",        /* 4-byte */
        "\xC3",                          /* truncated lead */
        "\x1b(B charset",
        "\x1b[99999999999999999999m",    /* param overflow */
        "\x1b[;;;;;;;;;;;;;;;;m",
        "\x1b[38;5;123;48;2;1;2;3m",
        "\x08\x08\x08" "backspace",
        "\x7F\x1B[C\x00controls",
    };
    char row[1024];
    for (size_t s = 0; s < sizeof seeds / sizeof seeds[0]; ++s) {
        zd_term_init(&t, 24, 80);
        zd_term_write(&t, seeds[s], (uint32_t)strlen((const char *)seeds[s]));
        CHECK(t.cur_x <= t.cols && t.cur_y < t.rows, "term seed cursor bounds");
        uint32_t n = zd_term_row_text(&t, 0, row, sizeof row);
        CHECK(n < sizeof row && row[n] == 0, "term seed row_text");
        /* mutate each seed */
        for (int it = 0; it < 3000; ++it) {
            uint8_t buf[64];
            size_t len = strlen((const char *)seeds[s]);
            if (len > sizeof buf) len = sizeof buf;
            memcpy(buf, seeds[s], len);
            uint32_t m = 1 + rb(8);
            for (uint32_t k = 0; k < m && len; ++k) buf[rb((uint32_t)len)] = (uint8_t)rnd();
            zd_term_write(&t, buf, (uint32_t)len);
            CHECK(t.cur_x <= t.cols && t.cur_y < t.rows, "term cursor bounds");
            CHECK(t.seq_len <= ZD_TERM_OSC_MAX, "term seq_len bound");
        }
        n = zd_term_row_text(&t, 0, row, sizeof row);
        CHECK(n < sizeof row && row[n] == 0, "term row_text bound");
        (void)zd_term_scrollback_line(&t, 0, t.lines[0], t.cols); /* range-checked API */
    }
    /* pure random streams */
    for (int it = 0; it < 150000; ++it) {
        uint8_t buf[128];
        uint32_t n = rb(sizeof buf);
        for (uint32_t i = 0; i < n; ++i) {
            uint32_t k = rb(8);
            buf[i] = (uint8_t)(k < 3 ? 0x1B :                 /* ESC pressure */
                               k < 4 ? (uint8_t)(0x40 + rb(0x40)) : /* CSI finals */
                               k < 6 ? (uint8_t)(0x20 + rb(0x60)) : /* printable */
                                       (uint8_t)rnd());
        }
        zd_term_write(&t, buf, n);
        CHECK(t.cur_x <= t.cols && t.cur_y < t.rows, "term rand cursor");
        if ((it & 0xFF) == 0) {
            uint32_t rn = zd_term_row_text(&t, rb(t.rows), row, sizeof row);
            CHECK(rn < sizeof row && row[rn] == 0, "term rand row_text");
        }
    }
}

/* ---------------- zd_formula_parse / eval ---------------- */
static void fuzz_formula(void) {
    static const char *seeds[] = {
        "1+2*3", "sqrt(4)", "2^10", "1/0", "a+b", "(((", "1e308*10",
        "-5+3", "10%3", "0.1+0.2", "max(1,2)", "abs(-7)",
        "((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((((1))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))))",
        "1..2", "++", "99999999999999999999", "x", "", " ",
        "2^2^2^2^2^2^2^2", "sqrt(-1)", "1e-400", "0/0",
    };
    struct zd_formula f;
    double out = 0;
    for (size_t s = 0; s < sizeof seeds / sizeof seeds[0]; ++s) {
        zd_formula_init(&f);
        int rc = zd_formula_parse(&f, seeds[s]);
        CHECK(rc == 0 || rc == -22, "formula seed rc");
        if (rc == 0) {
            ++acc;
            CHECK(f.node_count <= ZD_FORMULA_NODES, "formula node cap");
            CHECK(f.root >= 0 && (uint32_t)f.root < f.node_count, "formula root range");
            int erc = zd_formula_eval(&f, &out);
            CHECK(erc == 0 || erc == -22 || erc == -2, "formula eval rc");
            if (erc == 0) CHECK(isfinite(out), "formula eval finite");
        } else ++rej;
        /* mutations */
        for (int it = 0; it < 4000; ++it) {
            char buf[256];
            size_t n = strlen(seeds[s]);
            if (n >= sizeof buf) n = sizeof buf - 1;
            memcpy(buf, seeds[s], n + 1);
            uint32_t m = 1 + rb(6);
            for (uint32_t k = 0; k < m && n; ++k) buf[rb((uint32_t)n)] = (char)(0x20 + rb(0x5F));
            zd_formula_init(&f);
            rc = zd_formula_parse(&f, buf);
            CHECK(rc == 0 || rc == -22, "formula mut rc");
            if (rc == 0) {
                ++acc;
                CHECK(f.node_count <= ZD_FORMULA_NODES, "formula mut cap");
                CHECK(f.root >= 0 && (uint32_t)f.root < f.node_count, "formula mut root");
                int erc = zd_formula_eval(&f, &out);
                CHECK(erc == 0 || erc == -22 || erc == -2, "formula mut eval");
                if (erc == 0) CHECK(isfinite(out), "formula mut finite");
            } else ++rej;
        }
    }
    /* random expressions */
    for (int it = 0; it < 120000; ++it) {
        char buf[160];
        uint32_t n = rb(sizeof buf);
        static const char alphabet[] = "0123456789+-*/%^(). abcdefgh";
        for (uint32_t i = 0; i < n; ++i) buf[i] = alphabet[rb(sizeof alphabet - 1)];
        buf[n] = 0;
        zd_formula_init(&f);
        int rc = zd_formula_parse(&f, buf);
        CHECK(rc == 0 || rc == -22, "formula rand rc");
        if (rc == 0) {
            ++acc;
            CHECK(f.node_count <= ZD_FORMULA_NODES, "formula rand cap");
            int erc = zd_formula_eval(&f, &out);
            CHECK(erc == 0 || erc == -22 || erc == -2, "formula rand eval");
            if (erc == 0) CHECK(isfinite(out), "formula rand finite");
        } else ++rej;
    }
}

/* ---------------- zd_nlp_parse ---------------- */
static void fuzz_nlp(void) {
    static const char *seeds[] = {
        "update the kernel to 2.4.1", "kernel ka update kar do 2.4.1",
        "system band karo", "zeroos install karo nano", "backup le lo",
        "browser kholo", "mat update karo", "search karo files",
        "reboot karo abhi", "", "   ", "karo", "kya hai ye",
        "update update update", "\x01\x02\x03", "12345",
    };
    struct zd_nlp_intent in;
    for (size_t s = 0; s < sizeof seeds / sizeof seeds[0]; ++s) {
        memset(&in, 0x5A, sizeof in);
        int rc = zd_nlp_parse(seeds[s], &in);
        CHECK(rc == 0 || rc < 0, "nlp seed rc");
        if (rc == 0) {
            ++acc;
            CHECK(in.kind >= 0 && in.kind < ZD_NLP_INTENT_COUNT, "nlp kind");
            CHECK(in.confidence <= ZD_NLP_CONFIDENCE_MAX, "nlp confidence");
            CHECK(memchr(in.target, 0, sizeof in.target), "nlp target nul");
            CHECK(memchr(in.version, 0, sizeof in.version), "nlp version nul");
            CHECK(in.negated <= 1, "nlp negated");
        } else ++rej;
        for (int it = 0; it < 3000; ++it) {
            char buf[240];
            size_t n = strlen(seeds[s]);
            memcpy(buf, seeds[s], n + 1);
            uint32_t m = 1 + rb(6);
            for (uint32_t k = 0; k < m && n; ++k) buf[rb((uint32_t)n)] = (char)(rnd() & 0xFF);
            memset(&in, 0x5A, sizeof in);
            rc = zd_nlp_parse(buf, &in);
            CHECK(rc == 0 || rc < 0, "nlp mut rc");
            if (rc == 0) {
                ++acc;
                CHECK(in.kind >= 0 && in.kind < ZD_NLP_INTENT_COUNT, "nlp mut kind");
                CHECK(in.confidence <= ZD_NLP_CONFIDENCE_MAX, "nlp mut conf");
                CHECK(memchr(in.target, 0, sizeof in.target), "nlp mut target nul");
                CHECK(memchr(in.version, 0, sizeof in.version), "nlp mut version nul");
                CHECK(in.negated <= 1, "nlp mut negated");
            } else ++rej;
        }
    }
    for (int it = 0; it < 150000; ++it) {
        char buf[200];
        uint32_t n = rb(sizeof buf);
        static const char words[] = "update install launch backup restore search reboot karo mat nahi the kernel to version ";
        size_t wl = sizeof words - 1;
        for (uint32_t i = 0; i < n; ++i)
            buf[i] = (rb(3) ? words[rb((uint32_t)wl)] : (char)(0x20 + rb(0x5F)));
        buf[n] = 0;
        memset(&in, 0x5A, sizeof in);
        int rc = zd_nlp_parse(buf, &in);
        CHECK(rc == 0 || rc < 0, "nlp rand rc");
        if (rc == 0) {
            ++acc;
            CHECK(in.kind >= 0 && in.kind < ZD_NLP_INTENT_COUNT, "nlp rand kind");
            CHECK(in.confidence <= ZD_NLP_CONFIDENCE_MAX, "nlp rand conf");
            CHECK(memchr(in.target, 0, sizeof in.target), "nlp rand target nul");
            CHECK(memchr(in.version, 0, sizeof in.version), "nlp rand version nul");
            CHECK(in.negated <= 1, "nlp rand negated");
        } else ++rej;
    }
}

int main(void) {
    fuzz_term();
    printf("term   : acc=%lu rej=%lu chk=%lu\n", acc, rej, chk);
    acc = rej = chk = 0;
    fuzz_formula();
    printf("formula: acc=%lu rej=%lu chk=%lu\n", acc, rej, chk);
    acc = rej = chk = 0;
    fuzz_nlp();
    printf("nlp    : acc=%lu rej=%lu chk=%lu\n", acc, rej, chk);
    printf("V7 FUZZ ALL PASSED\n");
    return 0;
}
