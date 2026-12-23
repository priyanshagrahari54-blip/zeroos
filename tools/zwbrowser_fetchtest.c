/* zwbrowser_fetchtest.c — live end-to-end test of the ZeroBrowser network
 * path: zd_webhttp + ztls13 + embedded CA pool against a REAL site over
 * the real internet (run in the sandbox: github.com is allowlisted).
 *   ./zwb_fetchtest [url]
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "zwbrowser_net.h"
#include "zeroos/desktop/webdom.h"
#include "zeroos/desktop/weblayout.h"
#include "zeroos/desktop/webcookie.h"

/* generated: real CA bundle (concatenated DER, from certifi) */
#include "zwbrowser_ca.h"

static char body[1 << 19]; /* 512KB */

int main(int argc, char **argv) {
    static struct zd_webhttp http;
    static struct zwb_net net;
    static struct zd_webdom dom;
    static struct zd_weblayout lo;
    /* argv: [url ...] [extraCA.der] — several urls share one http object
     * (cookie jar + keep-alive persist across them) */
    const char *urls[8];
    int nurls = 0, ui;
    const char *url;
    struct zd_webhttp_request req;
    int r, hops = 0;

    for (ui = 1; ui < argc && nurls < 8; ++ui) {
        size_t l = strlen(argv[ui]);
        if (l > 4 && !strcmp(argv[ui] + l - 4, ".der"))
            continue; /* handled below as extra CA */
        urls[nurls++] = argv[ui];
    }
    if (nurls == 0) {
        urls[0] = "https://github.com/priyanshagrahari54-blip/zeroos";
        nurls = 1;
    }

    /* optional extra trust anchor (sandbox MITM root): argv[2] = DER file */
    static uint8_t ca_pool[262144];
    uint32_t ca_len = zwb_ca_len;
    memcpy(ca_pool, zwb_ca_pool, zwb_ca_len);
    {
        int ai;
        for (ai = 1; ai < argc; ++ai) {
            size_t l = strlen(argv[ai]);
            if (l > 4 && !strcmp(argv[ai] + l - 4, ".der")) {
                FILE *cf = fopen(argv[ai], "rb");
                if (cf) {
                    size_t n = fread(ca_pool + ca_len, 1, sizeof(ca_pool) - ca_len, cf);
                    fclose(cf);
                    ca_len += (uint32_t)n;
                    printf("(added extra CA %s: %zu bytes)\n", argv[ai], n);
                }
            }
        }
    }
    zwb_net_init(&net, ca_pool, ca_len);
    net.verbose = 1;
    zd_webhttp_init(&http, zwb_http_connect, zwb_http_read, zwb_http_write,
                    zwb_http_close, zwb_http_resolve, &net);
    zd_webhttp_set_connect_ex(&http, zwb_http_connect_ex);
    {
        static struct zd_cookiejar jar;
        zd_cookiejar_init(&jar, 0);
        zd_webhttp_set_cookie_jar(&http, &jar);
    }

    for (ui = 0; ui < nurls; ++ui) {
    url = urls[ui];
    hops = 0;
    for (;;) {
        memset(&req, 0, sizeof(req));
        req.url = url;
        req.method = ZD_WEBHTTP_M_GET;
        req.sink = (uint8_t *)body;
        req.sink_cap = sizeof(body) - 1;
        req.hops = (uint8_t)hops;
        r = zd_webhttp_begin(&http, &req, (uint64_t)time(NULL) * 1000u);
        if (r < 0) {
            printf("begin failed: %d\n", r);
            return 1;
        }
        for (;;) {
            r = zd_webhttp_pump(&http, (uint64_t)time(NULL) * 1000u);
            if (r == ZD_WEBHTTP_P_DONE)
                break;
            if (r == ZD_WEBHTTP_P_REDIRECT) {
                url = zd_webhttp_location(&http);
                hops++;
                printf("redirect -> %s\n", url);
                break;
            }
            if (r < 0) {
                printf("fetch failed: %d (state %d status %d)\n", r,
                       http.state, http.status);
                return 1;
            }
        }
        if (r == ZD_WEBHTTP_P_DONE)
            break;
    }
    if (ui + 1 < nurls) {
        printf("--- next url ---\n");
        continue;
    }
    body[http.sink_len] = 0;
    printf("HTTP %d, %u bytes, content-type: %s\n", http.status, http.sink_len,
           zd_webhttp_header(&http, "Content-Type") ? zd_webhttp_header(&http, "Content-Type") : "?");
    if (http.truncated)
        printf("(body truncated at sink cap)\n");

    if (http.status == 200) {
        int done = 0;
        struct zd_weblayout_viewport vp;
        zd_webdom_init(&dom);
        while (!done) {
            r = zd_webdom_parse(&dom, body, http.sink_len, 65536);
            if (r < 0) { printf("parse error %d\n", r); return 1; }
            done = r;
        }
        zd_weblayout_init(&lo);
        vp.width = 1024; vp.height = 720; vp.base_scale = 2;
        zd_weblayout_run(&lo, &dom, &vp);
        printf("rendered: nodes=%u attrs=%u links=%u ops=%u height=%d\n",
               dom.node_count, dom.attr_count, zd_webdom_link_count(&dom),
               lo.op_count, zd_weblayout_content_height(&lo));
    }
    } /* url loop */
    return 0;
}
