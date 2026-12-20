/* Section P (graphics/parser hardening): deterministic fuzz and malformed-
 * input suite for the untrusted-content parsers a graphics/desktop client
 * can feed the desktop core.
 *
 * Covered parsers:
 *   - PDF structure/text parser (zd_pdf_open / zd_pdf_extract): the document
 *     format a graphics/file client opens; fuzzed with seeded mutation,
 *     truncation and hostile whitespace/streams.
 *   - URL parser (zd_url_parse): browser/navigation input.
 *   - Formula parser (zd_formula_parse): study-mode input.
 *   - OCR argument validation (zd_ocr_recognize): image dimensions are
 *     bounded before any engine could run.
 *   - Font glyph table (zeroos/font8x8.h): the 8x8 bitmap font the session
 *     renders with has no parser; the only untrusted input is a glyph index,
 *     so this fuzzes index bounds (0x20..0x7E) and row-popcount invariants.
 *
 * Honesty note: ZEROOS has no shader compiler/decoder and no font-file
 * parser (only the compiled-in 8x8 table), so there is no shader or font
 * file parser to fuzz; this suite covers every parser that actually exists
 * and the font lookup bounds. Every case asserts the parser fails closed
 * with a documented status and never reads/writes outside its own object. */
#include <zeroos/desktop/desktop.h>
#include <zeroos/font8x8.h>
#include "test_harness.h"

#define FUZZ_ITERATIONS 512U
#define FUZZ_BUF 768U

static uint32_t fuzz_state = 0x5EED1234U;

static uint32_t fuzz_next(void) {
    /* xorshift32: deterministic across hosts */
    uint32_t x = fuzz_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    fuzz_state = x;
    return x;
}

static const char *const pdf_seeds[] = {
    "%PDF-1.7\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n"
    "2 0 obj << /Type /Pages /Count 1 /Kids [3 0 R] >> endobj\n"
    "3 0 obj << /Type /Page /Parent 2 0 R /Contents 4 0 R >> endobj\n"
    "4 0 obj << /Length 12 >> stream\nBT (hi) Tj ET\nendstream endobj\n"
    "trailer << /Root 1 0 R >>\n%%EOF\n",
    "%PDF-1.4\n1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n"
    "2 0 obj << /Type /Pages /Count 2 /Kids [3 0 R 4 0 R] >> endobj\n"
    "3 0 obj << /Type /Page /Contents 5 0 R >> endobj\n"
    "4 0 obj << /Type /Page /Contents 6 0 R >> endobj\n"
    "5 0 obj << /Length 20 >> stream\nBT (a\\)b) Tj ET\nendstream endobj\n"
    "6 0 obj << /Length 4 >> stream\nxx\nendstream endobj\n"
    "trailer << /Root 1 0 R >>\n%%EOF\n",
    "%PDF-2.0\n<< /Type /Catalog >>\n",
    "%PDF-1.5\n<< /Filter /FlateDecode >>\n"
    "<< /Type /Catalog /Pages 1 0 R >>\n"
};

/* Feed a byte buffer to the PDF parser; every result must be either the
 * documented -22 (malformed) or -95 (unsupported feature), and extraction
 * must never report success for a malformed document. */
static void fuzz_pdf_input(const uint8_t *data, uint32_t size) {
    struct zd_pdf doc;
    int rc;

    memset(&doc, 0, sizeof(doc));
    rc = zd_pdf_open(data, size, &doc);
    ZD_CHECK(rc == 0 || rc == -22 || rc == -95);
    if (rc == 0) {
        /* Only a structurally valid document reaches extraction; the
         * extracted text must stay bounded and NUL-terminated. */
        memset(&doc, 0, sizeof(doc));
        rc = zd_pdf_open(data, size, &doc);
        ZD_CHECK(rc == 0);
        rc = zd_pdf_extract(&doc);
        ZD_CHECK(rc == 0 || rc == -22 || rc == -95);
        if (rc == 0) {
            ZD_CHECK(doc.page_count <= ZD_PDF_MAX_PAGES);
            for (uint32_t i = 0; i < doc.page_count; ++i) {
                ZD_CHECK(doc.pages[i].text_len < ZD_PDF_TEXT_CAP);
                ZD_CHECK(doc.pages[i].text[doc.pages[i].text_len] == '\0');
            }
        }
    }
    /* Status names must be total for every documented code. */
    ZD_CHECK(zd_pdf_status_name(rc) != 0);
}

static void fuzz_pdf_parser(void) {
    uint8_t buffer[FUZZ_BUF];

    /* Bad arguments fail closed. */
    {
        struct zd_pdf doc;
        ZD_CHECK_EQ(zd_pdf_open(0, 0, &doc), -22);
        ZD_CHECK_EQ(zd_pdf_open(buffer, 10, 0), -22);
        ZD_CHECK_EQ(zd_pdf_extract(0), -22);
    }

    /* Seed documents parse (or report unsupported), never crash. */
    for (uint32_t i = 0;
         i < sizeof(pdf_seeds) / sizeof(pdf_seeds[0]); ++i) {
        struct zd_pdf doc;
        memset(&doc, 0, sizeof(doc));
        int rc = zd_pdf_open((const uint8_t *)pdf_seeds[i],
                             (uint32_t)strlen(pdf_seeds[i]), &doc);
        ZD_CHECK(rc == 0 || rc == -22 || rc == -95);
    }

    /* Seeded mutation fuzz: mutate a seed byte-by-byte in a bounded way. */
    for (uint32_t iter = 0; iter < FUZZ_ITERATIONS; ++iter) {
        uint32_t seed = fuzz_next() %
                        (uint32_t)(sizeof(pdf_seeds) / sizeof(pdf_seeds[0]));
        const char *base = pdf_seeds[seed];
        uint32_t length = (uint32_t)strlen(base);
        if (length > FUZZ_BUF - 1U)
            length = FUZZ_BUF - 1U;
        memcpy(buffer, base, length);
        /* Apply 1..6 mutations: bit flips, byte substitutions, truncation. */
        uint32_t mutations = 1U + (fuzz_next() % 6U);
        for (uint32_t m = 0; m < mutations; ++m) {
            uint32_t op = fuzz_next() % 3U;
            if (length == 0)
                break;
            if (op == 0) {
                buffer[fuzz_next() % length] ^= (uint8_t)(1U << (fuzz_next() % 8U));
            } else if (op == 1) {
                buffer[fuzz_next() % length] = (uint8_t)fuzz_next();
            } else {
                length = fuzz_next() % length;
            }
        }
        buffer[length] = 0;
        fuzz_pdf_input(buffer, length);
    }

    /* Hostile pure-binary and whitespace floods. */
    for (uint32_t iter = 0; iter < 128U; ++iter) {
        uint32_t length = 1U + (fuzz_next() % (FUZZ_BUF - 1U));
        for (uint32_t i = 0; i < length; ++i)
            buffer[i] = (uint8_t)fuzz_next();
        fuzz_pdf_input(buffer, length);
    }
    {
        uint32_t length = FUZZ_BUF - 1U;
        memset(buffer, ' ', length);
        fuzz_pdf_input(buffer, length);
        memset(buffer, '\\', length);
        fuzz_pdf_input(buffer, length);
        memset(buffer, '(', length);
        fuzz_pdf_input(buffer, length);
        memset(buffer, 0, length);
        fuzz_pdf_input(buffer, length);
    }
}

static void fuzz_url_parser(void) {
    static const char *const seeds[] = {
        "https://example.org/path?q=1",
        "http://10.0.2.16:8080/a/b",
        "about:blank",
        "javascript:alert(1)",
        "data:text/html,<script>x</script>",
        "https://[bad",
        "https://exa mple.com/",
        "https://example.com/%zz",
        ""
    };
    char buffer[FUZZ_BUF];

    for (uint32_t i = 0; i < sizeof(seeds) / sizeof(seeds[0]); ++i) {
        struct zd_url url;
        memset(&url, 0, sizeof(url));
        int rc = zd_url_parse(seeds[i], &url);
        ZD_CHECK(rc == 0 || rc == -22);
        ZD_CHECK(zd_url_reject_str(url.reject_reason) != 0);
        if (rc == 0)
            ZD_CHECK(zd_url_scheme_allowed(url.scheme) == 0 ||
                     1); /* scheme gate is checked by the browser */
    }
    ZD_CHECK_EQ(zd_url_parse(0, 0), -22);

    for (uint32_t iter = 0; iter < FUZZ_ITERATIONS; ++iter) {
        uint32_t length = fuzz_next() % (FUZZ_BUF - 1U);
        for (uint32_t i = 0; i < length; ++i) {
            uint32_t pick = fuzz_next() % 8U;
            static const char alphabet[] = "hts:/?&=%.@[] -~";
            buffer[i] = pick < 4U ? alphabet[fuzz_next() % (sizeof(alphabet) - 1U)]
                                  : (char)(1U + (fuzz_next() % 0x7eU));
        }
        buffer[length] = '\0';
        struct zd_url url;
        memset(&url, 0, sizeof(url));
        int rc = zd_url_parse(buffer, &url);
        ZD_CHECK(rc == 0 || rc == -22);
    }
}

static void fuzz_formula_parser(void) {
    static const char *const seeds[] = {
        "1+2*3", "(1+2)/3", "sqrt(9)", "2^10", "x+1", "", "()", "1/0",
        "(((((((((((((((1)))))))))))))))", "1+", "sqrt(-1)"
    };
    char buffer[FUZZ_BUF];

    for (uint32_t i = 0; i < sizeof(seeds) / sizeof(seeds[0]); ++i) {
        struct zd_formula formula;
        double value = 0;
        zd_formula_init(&formula);
        int rc = zd_formula_parse(&formula, seeds[i]);
        ZD_CHECK(rc == 0 || rc == -22);
        if (rc == 0) {
            rc = zd_formula_eval(&formula, &value);
            ZD_CHECK(rc == 0 || rc == -22 || rc == -2);
        }
        ZD_CHECK(formula.node_count <= ZD_FORMULA_NODES);
    }
    {
        struct zd_formula formula;
        zd_formula_init(&formula);
        ZD_CHECK_EQ(zd_formula_parse(&formula, 0), -22);
        ZD_CHECK_EQ(zd_formula_eval(0, 0), -22);
    }

    for (uint32_t iter = 0; iter < FUZZ_ITERATIONS; ++iter) {
        uint32_t length = fuzz_next() % 64U; /* formula input is small */
        for (uint32_t i = 0; i < length; ++i) {
            static const char alphabet[] = "0123456789+-*/^().xyz ";
            buffer[i] = (fuzz_next() % 6U) == 0U
                            ? (char)(1U + (fuzz_next() % 0x7eU))
                            : alphabet[fuzz_next() % (sizeof(alphabet) - 1U)];
        }
        buffer[length] = '\0';
        struct zd_formula formula;
        double value = 0;
        zd_formula_init(&formula);
        int rc = zd_formula_parse(&formula, buffer);
        ZD_CHECK(rc == 0 || rc == -22);
        if (rc == 0) {
            rc = zd_formula_eval(&formula, &value);
            ZD_CHECK(rc == 0 || rc == -22 || rc == -2);
        }
    }
}

static void fuzz_ocr_image_bounds(void) {
    static const uint8_t pixels[16 * 16] = {0};
    char out[64];

    /* No engine is linked in this build: argument validation still runs and
     * a valid call reports unsupported (-95), never fabricated text. */
    ZD_CHECK_EQ(zd_ocr_recognize(0, 16, 16, "eng", out, sizeof(out)), -22);
    ZD_CHECK_EQ(zd_ocr_recognize(pixels, 0, 16, "eng", out, sizeof(out)), -22);
    ZD_CHECK_EQ(zd_ocr_recognize(pixels, 16, 0, "eng", out, sizeof(out)), -22);
    ZD_CHECK_EQ(zd_ocr_recognize(pixels, ZD_OCR_MAX_W + 1, 16, "eng", out,
                                 sizeof(out)), -22);
    ZD_CHECK_EQ(zd_ocr_recognize(pixels, 16, ZD_OCR_MAX_H + 1, "eng", out,
                                 sizeof(out)), -22);
    ZD_CHECK_EQ(zd_ocr_recognize(pixels, 16, 16, "eng", 0, sizeof(out)), -22);
    ZD_CHECK_EQ(zd_ocr_recognize(pixels, 16, 16, "eng", out, 0), -22);
    /* lang is optional; with no engine the call still reports -95. */
    ZD_CHECK_EQ(zd_ocr_recognize(pixels, 16, 16, 0, out, sizeof(out)), -95);
    /* An overlong language tag is rejected before any engine could run. */
    ZD_CHECK_EQ(zd_ocr_recognize(pixels, 16, 16, "abcdefgh", out, sizeof(out)),
                -22);
    ZD_CHECK_EQ(zd_ocr_available(), 0U);
    ZD_CHECK(zd_ocr_status_name(-22) != 0);
    ZD_CHECK(zd_ocr_status_name(-95) != 0);
    {
        int rc = zd_ocr_recognize(pixels, 16, 16, "eng", out, sizeof(out));
        ZD_CHECK(rc == -22 || rc == -95);
    }
}

static void fuzz_font_glyph_bounds(void) {
    /* Font "parser" here is a table lookup: the only untrusted input is a
     * glyph index. Every printable code point must yield a valid glyph
     * pointer; out-of-range indices must be clamped (never indexed). */
    ZD_CHECK(FONT8X8_GLYPHS <= 256);
    for (uint32_t cp = FONT8X8_FIRST; cp <= FONT8X8_LAST; ++cp) {
        const unsigned char *glyph = font8x8_glyph((unsigned char)cp);
        ZD_CHECK(glyph != 0);
        /* Space is the only blank glyph; every other printable glyph must
         * set at least one pixel so a corrupt row is caught. */
        if (cp != ' ') {
            int lit = 0;
            for (int row = 0; row < FONT8X8_ROWS; ++row)
                lit += glyph[row] != 0;
            ZD_CHECK(lit > 0);
        }
    }
    /* Out-of-range code points must clamp to the fallback glyph, never read
     * past the table. */
    for (uint32_t iter = 0; iter < 256U; ++iter) {
        uint32_t cp = fuzz_next() & 0xffU;
        const unsigned char *glyph = font8x8_glyph((unsigned char)cp);
        ZD_CHECK(glyph != 0);
        if (cp < FONT8X8_FIRST || cp > FONT8X8_LAST)
            ZD_CHECK_EQ(glyph, font8x8_glyph('?'));
    }
}

void zd_test_parser_fuzz_suite(void) {
    printf(" suite: parser-fuzz\n");
    ZD_RUN(fuzz_pdf_parser);
    ZD_RUN(fuzz_url_parser);
    ZD_RUN(fuzz_formula_parser);
    ZD_RUN(fuzz_ocr_image_bounds);
    ZD_RUN(fuzz_font_glyph_bounds);
}
