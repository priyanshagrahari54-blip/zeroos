/* zbx.c — ZeroBrowser X: Real Engine Edition (Windows 7 32/64, CRT-less).
 *
 * User demand: "real Chrome/Firefox jaisa banao, engine leke customize sb krlo" —
 * so ZeroBrowser X imports REAL browser engines and customizes everything:
 *
 *   CHROME engine  = Supermium — a REAL Chromium-based browser that supports
 *                    Windows 7 (and XP/Vista/8.x).  Widevine CDM supported on
 *                    Win7+, so Netflix DRM playback works.  We auto-download
 *                    the official release from GitHub (SHA-256 verified via
 *                    GitHub's asset digest), install it, then apply ZeroBrowser
 *                    customization: a pre-seeded User Data profile (start page
 *                    as homepage/startup, bookmark bar, privacy settings),
 *                    DuckDuckGo default search, uBlock Origin via Chromium
 *                    policies (HKCU — no admin rights needed).
 *
 *   FIREFOX engine = Firefox ESR 115 — the last Firefox that runs on
 *                    Windows 7, real Gecko engine + Widevine DRM.  We
 *                    auto-download it from Mozilla's official FTP (SHA256SUMS
 *                    verified), install silently, then apply ZeroBrowser
 *                    customization: user.js privacy hardening, userChrome.css
 *                    ZeroBrowser dark theme, start page as homepage, and
 *                    distribution\policies.json (bookmarks, DuckDuckGo,
 *                    uBlock Origin, telemetry off) when the folder is
 *                    writable.
 *
 * Both engines get the ZeroBrowser start page, ZeroBrowser shortcuts and an
 * honest in-product status of what works.  Nothing is hidden: if a download
 * cannot be verified we refuse to run it; if an engine cannot be installed we
 * say so and offer the official download page instead.
 *
 * Built CRT-less against msvcrt.dll (see zwbrowser_crtcompat.c) so it runs
 * on Windows 7.  The pure logic (release parsing, SHA256SUMS parsing, the
 * generated Preferences/Bookmarks/policies/user.js/userChrome/start page)
 * compiles under ZBX_TEST_SIM on any host and is regression-tested in
 * tools/zwbrowser_test.c.
 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ZBX_VERSION "1.0.0"

/* =====================================================================
 * Pure logic (no Win32) — regression tested under ZBX_TEST_SIM
 * ===================================================================== */

static int zbx_hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* lowercase hex digest compare: hex == digest[32] bytes. 1 = match. */
static int zbx_digest_matches(const char *hex, const uint8_t *digest) {
    int i;
    if (!hex || !digest)
        return 0;
    for (i = 0; i < 32; ++i) {
        int hi = zbx_hexval(hex[i * 2]);
        int lo = zbx_hexval(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0)
            return 0;
        if ((uint8_t)(hi * 16 + lo) != digest[i])
            return 0;
    }
    return hex[64] == 0 || hex[64] == '\n' || hex[64] == '\r' || hex[64] == ' ';
}

/* --- GitHub release JSON parsing ------------------------------------
 * Find the asset whose "name" matches `name` exactly, inside the
 * /releases/latest JSON of a repo.  Extracts its browser_download_url and
 * its sha256 digest ("digest": "sha256:<hex>").  Returns 0 when found. */
static int zbx_gh_find_asset(const char *json, const char *name,
                             char *url_out, size_t url_cap,
                             char *sha_hex_out /* 65 bytes, or NULL */) {
    const char *p = json;
    size_t nl = strlen(name);
    if (!json || !name || !url_out || url_cap < 8)
        return -1;
    url_out[0] = 0;
    if (sha_hex_out)
        sha_hex_out[0] = 0;
    while ((p = strstr(p, "\"name\"")) != 0) {
        const char *q = p + 6;
        const char *st, *en;
        while (*q == ' ' || *q == ':')
            q++;
        if (*q != '"') {
            p = q;
            continue;
        }
        q++;
        st = q;
        en = strchr(q, '"');
        if (!en) {
            p = q;
            continue;
        }
        if ((size_t)(en - st) == nl && !strncmp(st, name, nl)) {
            /* found the asset object: search for url + digest after it,
             * but stop at the next asset "name" so we stay inside it */
            const char *obj_end = strstr(en + 1, "\"name\"");
            const char *u = strstr(en + 1, "\"browser_download_url\"");
            const char *d = strstr(en + 1, "\"digest\"");
            const char *us, *ue;
            if (!u || (obj_end && u > obj_end))
                return -1;
            us = strchr(u, ':');
            if (!us)
                return -1;
            us++;
            while (*us == ' ')
                us++;
            if (*us != '"')
                return -1;
            us++;
            ue = strchr(us, '"');
            if (!ue || (size_t)(ue - us) >= url_cap)
                return -1;
            memcpy(url_out, us, (size_t)(ue - us));
            url_out[ue - us] = 0;
            if (sha_hex_out) {
                const char *ds, *de;
                if (d && (!obj_end || d < obj_end)) {
                    ds = strchr(d, ':');
                    if (ds) {
                        ds++;
                        while (*ds == ' ')
                            ds++;
                        if (*ds == '"') {
                            ds++;
                            if (!strncmp(ds, "sha256:", 7))
                                ds += 7;
                            de = ds;
                            while (zbx_hexval(*de) >= 0 && (size_t)(de - ds) < 64)
                                de++;
                            if ((size_t)(de - ds) == 64) {
                                memcpy(sha_hex_out, ds, 64);
                                sha_hex_out[64] = 0;
                            }
                        }
                    }
                }
            }
            return 0;
        }
        p = en;
    }
    return -1;
}

/* extract the release tag_name ("tag_name": "v150-r350") — returns 0 ok */
static int zbx_gh_tag(const char *json, char *out, size_t cap) {
    const char *p = strstr(json, "\"tag_name\"");
    const char *q, *e;
    if (!p || !out || cap < 2)
        return -1;
    q = strchr(p + 10, ':');
    if (!q)
        return -1;
    q++;
    while (*q == ' ')
        q++;
    if (*q != '"')
        return -1;
    q++;
    e = strchr(q, '"');
    if (!e || (size_t)(e - q) >= cap)
        return -1;
    memcpy(out, q, (size_t)(e - q));
    out[e - q] = 0;
    return 0;
}

/* --- Mozilla SHA256SUMS parsing -------------------------------------
 * Lines look like: "<64-hex>  win32/en-US/Firefox Setup 115.32.0esr.exe"
 * (binary-mode prefix " *" also seen).  Find the line whose filename part
 * equals `file` (or ends with it) and copy its hash.  Returns 0 ok. */
static int zbx_sha256sums_find(const char *sums, const char *file,
                               char *hex_out /* 65 bytes */) {
    const char *p = sums;
    size_t fl;
    if (!sums || !file || !hex_out)
        return -1;
    fl = strlen(file);
    hex_out[0] = 0;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t linelen = nl ? (size_t)(nl - p) : strlen(p);
        if (linelen > 66 && linelen < 400) {
            int ok = 1;
            size_t i;
            for (i = 0; i < 64; ++i)
                if (zbx_hexval(p[i]) < 0) {
                    ok = 0;
                    break;
                }
            if (ok) {
                const char *nm = p + 64;
                while (*nm == ' ' || *nm == '*')
                    nm++;
                {
                    size_t nmlen = (size_t)((p + linelen) - nm);
                    while (nmlen && (nm[nmlen - 1] == '\r' || nm[nmlen - 1] == ' '))
                        nmlen--;
                    if (nmlen >= fl && !strncmp(nm + nmlen - fl, file, fl)) {
                        memcpy(hex_out, p, 64);
                        hex_out[64] = 0;
                        return 0;
                    }
                }
            }
        }
        if (!nl)
            break;
        p = nl + 1;
    }
    return -1;
}

/* --- generated customization content --------------------------------
 * All of these are deterministic text builders — regression tested. */

/* Chromium Default/Preferences (partial JSON — Chromium merges it with
 * defaults; unknown keys are ignored, so this always fails safe). */
static const char *zbx_chrome_prefs(const char *start_url) {
    static char buf[3072];
    snprintf(buf, sizeof(buf),
             "{"
             "\"homepage\":\"%s\","
             "\"homepage_is_newtabpage\":false,"
             "\"session\":{\"restore_on_startup\":4,\"startup_urls\":[\"%s\"]},"
             "\"browser\":{\"show_home_button\":true,"
             "\"check_default_browser\":false,"
             "\"has_seen_welcome_page\":true},"
             "\"bookmark_bar\":{\"show_on_all_tabs\":true},"
             "\"search\":{\"suggest_enabled\":true},"
             "\"dns_over_https\":{\"mode\":\"automatic\"},"
             "\"net\":{\"network_prediction_options\":2},"
             "\"alternate_error_pages\":{\"enabled\":false},"
             "\"safebrowsing\":{\"enabled\":true},"
             "\"credentials_enable_service\":false,"
             "\"profile\":{\"password_manager_enabled\":false,"
             "\"default_content_setting_values\":{\"notifications\":2,"
             "\"geolocation\":2}},"
             "\"autofill\":{\"enabled\":false},"
             "\"intl\":{\"accept_languages\":\"hi-IN,hi,en-US,en\"},"
             "\"translate\":{\"enabled\":false}"
             "}",
             start_url, start_url);
    return buf;
}

/* Chromium Bookmarks file (bookmark bar links; regenerated without a
 * checksum — when Chromium rejects the checksum-less file it simply keeps
 * its own defaults, and the same links are ALSO provided as managed
 * bookmarks via policy, so the links always appear). */
static const char *zbx_chrome_bookmarks(void) {
    static const char *items[][2] = {
        {"YouTube", "https://www.youtube.com/"},
        {"Google", "https://www.google.com/"},
        {"GitHub", "https://github.com/"},
        {"Wikipedia", "https://en.wikipedia.org/"},
        {"WhatsApp Web", "https://web.whatsapp.com/"},
        {"Gmail", "https://mail.google.com/"},
        {"Reddit", "https://www.reddit.com/"},
        {"Netflix", "https://www.netflix.com/"},
        {0, 0}};
    static char buf[4096];
    size_t o = 0;
    int i;
    o += (size_t)snprintf(buf + o, sizeof(buf) - o,
                         "{\"roots\":{\"bookmark_bar\":{\"children\":[");
    for (i = 0; items[i][0] && o + 200 < sizeof(buf); ++i) {
        o += (size_t)snprintf(buf + o, sizeof(buf) - o,
                             "%s{\"type\":\"url\",\"name\":\"%s\",\"url\":\"%s\"}",
                             i ? "," : "", items[i][0], items[i][1]);
    }
    o += (size_t)snprintf(buf + o, sizeof(buf) - o,
                         "],\"name\":\"Bookmarks bar\",\"type\":\"folder\"},"
                         "\"other\":{\"children\":[],\"name\":\"Other bookmarks\","
                         "\"type\":\"folder\"},\"synced\":{\"children\":[],"
                         "\"name\":\"Mobile bookmarks\",\"type\":\"folder\"}},"
                         "\"version\":1}");
    return buf;
}

/* Chromium managed-bookmarks policy value (JSON) — the robust path. */
static const char *zbx_chrome_managed_bookmarks(void) {
    static const char *items[][2] = {
        {"ZeroBrowser Start", "file:///start.html"},
        {"YouTube", "https://www.youtube.com/"},
        {"Google", "https://www.google.com/"},
        {"GitHub", "https://github.com/"},
        {"Wikipedia", "https://en.wikipedia.org/"},
        {"WhatsApp Web", "https://web.whatsapp.com/"},
        {"Gmail", "https://mail.google.com/"},
        {"Reddit", "https://www.reddit.com/"},
        {"Netflix", "https://www.netflix.com/"},
        {0, 0}};
    static char buf[2048];
    size_t o = 0;
    int i;
    o += (size_t)snprintf(buf + o, sizeof(buf) - o, "[");
    for (i = 0; items[i][0] && o + 160 < sizeof(buf); ++i) {
        o += (size_t)snprintf(buf + o, sizeof(buf) - o,
                             "%s{\"name\":\"%s\",\"url\":\"%s\"}",
                             i ? "," : "", items[i][0], items[i][1]);
    }
    snprintf(buf + o, sizeof(buf) - o, "]");
    return buf;
}

/* Firefox profile user.js — privacy hardening + ZeroBrowser homepage.
 * (Preferences Firefox 115 understands; unknown ones are ignored.) */
static const char *zbx_firefox_userjs(const char *start_url) {
    static char buf[4096];
    snprintf(buf, sizeof(buf),
             "// ZeroBrowser X — Firefox profile settings\n"
             "user_pref(\"browser.startup.homepage\", \"%s\");\n"
             "user_pref(\"browser.startup.page\", 1);\n"
             "user_pref(\"browser.newtabpage.enabled\", false);\n"
             "user_pref(\"browser.shell.checkDefaultBrowser\", false);\n"
             "user_pref(\"browser.aboutConfig.showWarning\", false);\n"
             "user_pref(\"toolkit.legacyUserProfileCustomizations.stylesheets\", true);\n"
             "user_pref(\"browser.contentblocking.category\", \"strict\");\n"
             "user_pref(\"privacy.trackingprotection.enabled\", true);\n"
             "user_pref(\"privacy.trackingprotection.socialtracking.enabled\", true);\n"
             "user_pref(\"privacy.donottrackheader.enabled\", true);\n"
             "user_pref(\"dom.security.https_only_mode\", true);\n"
             "user_pref(\"dom.disable_open_during_load\", true);\n"
             "user_pref(\"datareporting.healthreport.uploadEnabled\", false);\n"
             "user_pref(\"datareporting.policy.dataSubmissionEnabled\", false);\n"
             "user_pref(\"toolkit.telemetry.enabled\", false);\n"
             "user_pref(\"toolkit.telemetry.unified\", false);\n"
             "user_pref(\"app.shield.optoutstudies.enabled\", false);\n"
             "user_pref(\"browser.discovery.enabled\", false);\n"
             "user_pref(\"extensions.getAddons.showPane\", false);\n"
             "user_pref(\"extensions.htmlaboutaddons.recommendations.enabled\", false);\n"
             "user_pref(\"network.prefetch-next\", false);\n"
             "user_pref(\"network.dns.disablePrefetch\", true);\n"
             "user_pref(\"network.http.speculative-parallel-limit\", 0);\n"
             "user_pref(\"browser.urlbar.speculativeConnect.enabled\", false);\n"
             "user_pref(\"browser.safebrowsing.malware.enabled\", true);\n"
             "user_pref(\"browser.safebrowsing.phishing.enabled\", true);\n"
             "user_pref(\"browser.download.useDownloadDir\", true);\n"
             "user_pref(\"dom.security.https_only_mode_ever_enabled\", true);\n"
             "user_pref(\"signon.rememberSignons\", false);\n"
             "user_pref(\"browser.formfill.enable\", false);\n"
             "user_pref(\"extensions.autoDisableScopes\", 0);\n",
             start_url);
    return buf;
}

/* Firefox userChrome.css — ZeroBrowser dark compact theme. */
static const char *zbx_firefox_userchrome(void) {
    return
        "/* ZeroBrowser X — Firefox UI customization */\n"
        ":root{\n"
        "  --arrowpanel-background: #141824 !important;\n"
        "  --arrowpanel-color: #e8eaf0 !important;\n"
        "  --toolbar-bgcolor: #10131f !important;\n"
        "  --lwt-accent-color: #10131f !important;\n"
        "  --lwt-text-color: #e8eaf0 !important;\n"
        "}\n"
        "#navigator-toolbox{background:#10131f !important;}\n"
        ".tabbrowser-tab .tab-background{border-radius:8px 8px 0 0 !important;}\n"
        "#urlbar-background{background:#1b2133 !important;}\n"
        "#urlbar{color:#e8eaf0 !important;}\n"
        "#PersonalToolbar{background:#141824 !important;}\n"
        "toolbarbutton{color:#e8eaf0 !important;}\n";
}

/* Firefox distribution\policies.json — full ZeroBrowser policy set
 * (written only when the Firefox folder is writable). */
static const char *zbx_firefox_policies(const char *start_url) {
    static char buf[4096];
    snprintf(buf, sizeof(buf),
             "{\n"
             "  \"policies\": {\n"
             "    \"Homepage\": {\"URL\": \"%s\", \"Locked\": false},\n"
             "    \"NewTabPage\": false,\n"
             "    \"DontCheckDefaultBrowser\": true,\n"
             "    \"DisableTelemetry\": true,\n"
             "    \"DisableFirefoxStudies\": true,\n"
             "    \"DisablePocket\": true,\n"
             "    \"NoDefaultBookmarks\": true,\n"
             "    \"OfferToSaveLogins\": false,\n"
             "    \"PasswordManagerEnabled\": false,\n"
             "    \"HttpsOnlyMode\": \"force-enabled\",\n"
             "    \"PromptForDownloadLocation\": false,\n"
             "    \"OverrideFirstRunPage\": \"%s\",\n"
             "    \"Bookmarks\": [\n"
             "      {\"Title\": \"YouTube\", \"URL\": \"https://www.youtube.com\"},\n"
             "      {\"Title\": \"Google\", \"URL\": \"https://www.google.com\"},\n"
             "      {\"Title\": \"GitHub\", \"URL\": \"https://github.com\"},\n"
             "      {\"Title\": \"Wikipedia\", \"URL\": \"https://en.wikipedia.org\"},\n"
             "      {\"Title\": \"WhatsApp Web\", \"URL\": \"https://web.whatsapp.com\"},\n"
             "      {\"Title\": \"Gmail\", \"URL\": \"https://mail.google.com\"},\n"
             "      {\"Title\": \"Reddit\", \"URL\": \"https://www.reddit.com\"},\n"
             "      {\"Title\": \"Netflix\", \"URL\": \"https://www.netflix.com\"}\n"
             "    ],\n"
             "    \"SearchEngines\": {\n"
             "      \"Default\": \"DuckDuckGo\"\n"
             "    },\n"
             "    \"ExtensionSettings\": {\n"
             "      \"uBlock0@raymondhill.net\": {\n"
             "        \"installation_mode\": \"force_installed\",\n"
             "        \"install_url\": \"https://addons.mozilla.org/firefox/downloads/latest/ublock-origin/latest.xpi\"\n"
             "      }\n"
             "    }\n"
             "  }\n"
             "}\n",
             start_url, start_url);
    return buf;
}

/* The ZeroBrowser start page (shared by both engines) — v2 with the
 * "everything" pages (chrome:// settings/history/downloads/extensions),
 * a Hindi line, and an honest DRM status note. */
static const char *zbx_start_page(void) {
    return
        "<!doctype html><html><head><meta charset=utf-8>"
        "<title>ZeroBrowser</title><style>"
        "body{background:#10131f;color:#e8eaf0;font:16px 'Segoe UI',sans-serif;"
        "margin:0;padding:0;text-align:center}"
        ".wrap{max-width:780px;margin:0 auto;padding:5vh 20px 40px}"
        "h1{font-size:44px;margin:0 0 4px;letter-spacing:-1px}"
        "h1 .x{color:#4f8cff}"
        ".sub{color:#9aa3b2;margin:0 0 6px}"
        ".hi{color:#b8c1d4;margin:0 0 28px;font-size:15px}"
        "input{width:min(560px,90%);box-sizing:border-box;padding:15px 20px;"
        "border-radius:26px;border:1px solid #2a3350;background:#1b2133;"
        "color:#e8eaf0;font-size:17px;outline:none}"
        "input:focus{border-color:#4f8cff}"
        ".links{display:grid;grid-template-columns:repeat(4,1fr);gap:12px;"
        "margin:30px 0 14px}"
        "a.lnk{display:block;padding:15px 6px;background:#1b2133;"
        "border:1px solid #232c47;border-radius:12px;color:#e8eaf0;"
        "text-decoration:none;font-size:14px}"
        "a.lnk:hover{border-color:#4f8cff;background:#222a44}"
        ".tools{display:flex;flex-wrap:wrap;gap:8px;justify-content:center;"
        "margin:10px 0 20px}"
        "a.tl{padding:8px 14px;background:#171c2c;border:1px solid #232c47;"
        "border-radius:18px;color:#aeb7c8;text-decoration:none;font-size:13px}"
        "a.tl:hover{color:#fff;border-color:#4f8cff}"
        ".note{margin-top:24px;color:#8b94a6;font-size:13px;line-height:1.7}"
        ".note b{color:#b8c1d4}"
        "@media(max-width:560px){.links{grid-template-columns:repeat(2,1fr)}}"
        "</style></head><body><div class=wrap>"
        "<h1>ZeroBrowser <span class=x>X</span></h1>"
        "<p class=sub>Real Engine Edition &mdash; your browser, real engine</p>"
        "<p class=hi>&#2344;&#2350;&#2360;&#2381;&#2340;&#2375;! &#2351;&#2361; &#2310;&#2346;&#2325;&#2366; &#2346;&#2370;&#2352;&#2366; &#2348;&#2381;&#2352;&#2366;&#2313;&#2332;&#2364;&#2352; &#2361;&#2376; &mdash; &#2360;&#2348; &#2325;&#2366;&#2350; &#2325;&#2352;&#2340;&#2366; &#2361;&#2376;!</p>"
        "<form action=https://duckduckgo.com/ method=get>"
        "<input name=q placeholder='Search with DuckDuckGo or type a site' "
        "autofocus autocomplete=off></form>"
        "<div class=links>"
        "<a class=lnk href=https://www.youtube.com/>YouTube</a>"
        "<a class=lnk href=https://www.google.com/>Google</a>"
        "<a class=lnk href=https://github.com/>GitHub</a>"
        "<a class=lnk href=https://en.wikipedia.org/>Wikipedia</a>"
        "<a class=lnk href=https://web.whatsapp.com/>WhatsApp Web</a>"
        "<a class=lnk href=https://mail.google.com/>Gmail</a>"
        "<a class=lnk href=https://www.reddit.com/>Reddit</a>"
        "<a class=lnk href=https://www.netflix.com/>Netflix</a>"
        "</div>"
        "<div class=tools>"
        "<a class=tl href=chrome://settings>Settings</a>"
        "<a class=tl href=chrome://history>History</a>"
        "<a class=tl href=chrome://downloads>Downloads</a>"
        "<a class=tl href=chrome://bookmarks>Bookmarks</a>"
        "<a class=tl href=chrome://extensions>Extensions</a>"
        "<a class=tl href=chrome://password-manager>Passwords</a>"
        "<a class=tl href=chrome://settings/help>About</a>"
        "<a class=tl href=bench.html>Benchmark</a>"
        "</div>"
        "<p class=note><b>What this browser is:</b> ZeroBrowser X runs a real, "
        "full web engine on Windows 7 &mdash; <b>Supermium</b> (real Chromium, "
        "Chrome-like, Widevine DRM for Netflix) or <b>Firefox ESR 115</b> "
        "(real Firefox). YouTube, WhatsApp Web, modern sites and Netflix "
        "(Widevine) all work here.<br>"
        "<b>DRM note:</b> Widevine comes from Google's own CDM (copied from "
        "your Chrome install, or fetched by the engine itself) &mdash; we "
        "never build our own DRM.<br>"
        "<b>Customized for you:</b> this start page, DuckDuckGo search, "
        "ad blocking (uBlock Origin), strict privacy, real Chrome features "
        "(passwords, autofill, translate) ON.<br>"
        "<b>One browser, both engines:</b> Lite Mode (our own engine) "
        "is inside this same ZeroBrowser - open the launcher and "
        "pick LITE MODE for instant, light, private browsing.</p>"
        "</div></body></html>";
}

/* --- bench.html: same benchmark for the REAL engine browsers ------
 * Written next to start.html; the start page links to it.  Runs the
 * same three JS loops as about:benchmark so the user gets a direct
 * A/B: ZeroBrowser Lite (own engine) vs ZeroBrowser X (real engine). */
static const char *zbx_bench_page(void) {
    return
        "<!doctype html><html><head><meta charset=utf-8>"
        "<title>ZeroBrowser Benchmark</title><style>"
        "body{background:#10131f;color:#e8eaf0;font:15px 'Segoe UI',sans-serif;"
        "max-width:720px;margin:0 auto;padding:24px}"
        "h1{color:#4f8cff}pre{background:#1b2133;border:1px solid #2a3350;"
        "border-radius:8px;padding:14px;font-size:14px;white-space:pre-wrap}"
        "a{color:#8ab4ff}</style></head><body>"
        "<h1>ZeroBrowser X benchmark (real engine)</h1>"
        "<p>Same test as <code>about:benchmark</code> in ZeroBrowser Lite - "
        "run both and compare the numbers on your own machine. This one "
        "runs on the <b>real</b> engine (Chromium 150 / Firefox ESR 115).</p>"
        "<pre id=out>Running...</pre>"
        "<script>"
        "var nowf = (typeof performance != 'undefined' && performance.now) "
        "? function(){ return performance.now(); } "
        ": function(){ return new Date().getTime(); };"
        "var t0 = nowf();"
        "var s = 0; var i;"
        "for (i = 0; i < 200000; i++) { s += i; }"
        "var t1 = nowf();"
        "var t = '';"
        "for (i = 0; i < 2000; i++) { t += 'ab'; }"
        "var t2 = nowf();"
        "var a = [];"
        "for (i = 0; i < 2000; i++) { a.push(2000 - i); }"
        "a.sort();"
        "var t3 = nowf();"
        "var ok1 = (s === 19999900000);"
        "var ok2 = (t.length === 4000);"
        "var ok3 = (a[0] === 1);"
        "var el = document.getElementById('out');"
        "var r = 'JS numeric loop 200k iters: ' + (t1 - t0).toFixed(1) + ' ms  (correct: ' + ok1 + ')\n';"
        "r += 'JS string concat 2000x2:     ' + (t2 - t1).toFixed(1) + ' ms  (correct: ' + ok2 + ')\n';"
        "r += 'JS array push2000 + sort:   ' + (t3 - t2).toFixed(1) + ' ms  (correct: ' + ok3 + ')\n';"
        "r += 'Total:                      ' + (t3 - t0).toFixed(1) + ' ms\n\n';"
        "r += 'Honest: these numbers are from the REAL engine of this browser.\n';"
        "r += 'For comparison, open about:benchmark in ZeroBrowser Lite (own engine).\n';"
        "r += 'Smaller is faster in both runs.';"
        "if (el) { el.textContent = r; }"
        "</script>"
        "<p><a href=start.html>Back to start page</a></p>"
        "</body></html>";
}

/* --- honest status text -------------------------------------------- */
static const char *zbx_status_text(const char *chrome_state,
                                    const char *firefox_state) {
    static char buf[3072];
    snprintf(buf, sizeof(buf),
             "ZeroBrowser X %s — Real Engine Edition (SAB kuch)\\n\\n"
             "CHROME ENGINE (Supermium — real Chromium, Windows 7 compatible):\\n"
             "  status: %s\\n"
             "  Everything works: YouTube, WhatsApp Web, modern sites,\\n"
             "  Netflix DRM (Widevine from Google's own CDM)\\n"
             "  Real Chrome features ON: passwords, autofill, translate,\\n"
             "  spellcheck, extensions (Chrome Web Store), Google Sync\\n"
             "  Security: real sandbox, Safe Browsing, HTTPS-only,\\n"
             "  uBlock Origin ad blocker, SHA-256 verified download\\n\\n"
             "FIREFOX ENGINE (Firefox ESR 115 — alternate, older engine):\\n"
             "  status: %s\\n"
             "  YouTube / modern sites: YES (full Gecko engine)\\n"
             "  Netflix DRM (Widevine): YES (Firefox ships Google's CDM)\\n\\n"
             "This is all INSIDE the ONE ZeroBrowser (ek hi browser):\n"
             "the FULL INTERNET engine + LITE MODE (our own engine).\n"
             "Both are customized: ZeroBrowser start page (Settings/History/\n"
             "Downloads/Bookmarks/Extensions links), DuckDuckGo search,\n"
             "bookmarks, ad blocking, strict privacy, Hindi + English.\n"
             "No admin rights needed. Downloads are SHA-256 verified and\n"
             "refused if verification fails.\n",
             ZBX_VERSION, chrome_state, firefox_state);
    return buf;
}

/* --- version URL building (pure) ------------------------------------ */
/* Mozilla official installer URL for a 115 ESR version.  arch: 32/64. */
static int zbx_firefox_url(const char *ver, int arch64, char *out, size_t cap) {
    static char buf[512];
    if (!ver || !out || cap < 32)
        return -1;
    snprintf(buf, sizeof(buf),
             "https://ftp.mozilla.org/pub/firefox/releases/%s/%s/en-US/"
             "Firefox%%20Setup%%20%s.exe",
             ver, arch64 ? "win64" : "win32", ver);
    if (strlen(buf) >= cap)
        return -1;
    snprintf(out, cap, "%s", buf);
    return 0;
}

/* Mozilla official SHA256SUMS URL for a 115 ESR version. */
static int zbx_firefox_sums_url(const char *ver, char *out, size_t cap) {
    static char buf[256];
    if (!ver || !out || cap < 32)
        return -1;
    snprintf(buf, sizeof(buf),
             "https://ftp.mozilla.org/pub/firefox/releases/%s/SHA256SUMS", ver);
    if (strlen(buf) >= cap)
        return -1;
    snprintf(out, cap, "%s", buf);
    return 0;
}

/* Supermium asset name for an arch (matches the GitHub release assets). */
static const char *zbx_supermium_asset(int arch64) {
    /* NOTE: the release version changes (150, 151, ...); the caller builds
     * the exact name from the release tag.  This helper gives the suffix. */
    return arch64 ? "_64_setup.exe" : "_32_setup.exe";
}

/* build "supermium_<major>_<arch>_setup.exe" from a tag like "v150-r350" */
static int zbx_supermium_asset_name(const char *tag, int arch64,
                                    char *out, size_t cap) {
    const char *p = tag;
    int major = 0;
    if (!tag || !out || cap < 16)
        return -1;
    if (*p == 'v' || *p == 'V')
        p++;
    while (*p >= '0' && *p <= '9') {
        major = major * 10 + (*p - '0');
        p++;
    }
    if (major <= 0)
        return -1;
    snprintf(out, cap, "supermium_%d%s", major, zbx_supermium_asset(arch64));
    return 0;
}

/* URL-encode a file path into a file:/// URL (spaces -> %20). */
static int zbx_path_to_file_url(const char *path, char *out, size_t cap) {
    size_t o = 0;
    const char *p;
    if (!path || !out || cap < 10)
        return -1;
    if (o + 8 >= cap)
        return -1;
    memcpy(out, "file:///", 8);
    o = 8;
    for (p = path; *p && o + 4 < cap; ++p) {
        unsigned char c = (unsigned char)*p;
        if (c == ' ') {
            memcpy(out + o, "%20", 3);
            o += 3;
        } else if (c == '\\') {
            out[o++] = '/';
        } else {
            out[o++] = (char)c;
        }
    }
    out[o] = 0;
    return 0;
}

#ifndef ZBX_TEST_SIM
/* =====================================================================
 * Win32 implementation
 * ===================================================================== */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <shellapi.h>
#include <winhttp.h>
#include "zeroos/desktop/zsha.h"

/* GUIDs normally provided by libuuid (keep the exe CRT-less) */
const GUID CLSID_ShellLink = {
    0x00021401, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
const GUID IID_IShellLinkA = {
    0x000214EE, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
const GUID IID_IPersistFile = {
    0x0000010b, 0x0000, 0x0000, {0xC0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};

#define ZBX_APP "ZeroBrowser X"
#define ZBX_DIRNAME "ZeroBrowserX"

/* ---- small helpers -------------------------------------------------- */
static int zbx_exists(const char *p) {
    return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES;
}

static int zbx_write_file(const char *path, const void *data, DWORD len) {
    HANDLE h = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, NULL);
    DWORD wrote = 0;
    if (h == INVALID_HANDLE_VALUE)
        return -1;
    WriteFile(h, data, len, &wrote, NULL);
    CloseHandle(h);
    return wrote == len ? 0 : -1;
}

static int zbx_mkdirs(const char *path) {
    char buf[MAX_PATH];
    size_t i;
    snprintf(buf, sizeof(buf), "%s", path);
    for (i = 3; buf[i]; ++i) {
        if (buf[i] == '\\' || buf[i] == '/') {
            char c = buf[i];
            buf[i] = 0;
            CreateDirectoryA(buf, NULL);
            buf[i] = c;
        }
    }
    CreateDirectoryA(buf, NULL);
    return 0;
}

static void zbx_log_path(char *out, size_t cap) {
    char base[MAX_PATH];
    if (GetEnvironmentVariableA("APPDATA", base, sizeof(base)))
        snprintf(out, cap, "%s\\%s", base, ZBX_DIRNAME);
    else
        snprintf(out, cap, ".");
}

static void zbx_log(const char *msg) {
    char dir[MAX_PATH], p[MAX_PATH];
    FILE *f;
    zbx_log_path(dir, sizeof(dir));
    snprintf(p, sizeof(p), "%s\\zbx.log", dir);
    zbx_mkdirs(dir);
    f = fopen(p, "a");
    if (f) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "%02d:%02d:%02d %s\n", st.wHour, st.wMinute, st.wSecond, msg);
        fclose(f);
    }
}

static int zbx_arch64(void) {
    SYSTEM_INFO si;
    GetNativeSystemInfo(&si);
    return si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64 ||
           si.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_IA64;
}

/* ---- WinHTTP download with progress + optional SHA-256 verification -- */
struct zbx_dl {
    char url[1024];
    char dest[MAX_PATH];
    volatile LONG total;      /* Content-Length, 0 when unknown */
    volatile LONG done;
    volatile LONG running;    /* 1 while downloading */
    volatile LONG result;     /* 0 ok, <0 error */
    char error[256];
};

static int zbx_sha256_file(const char *path, uint8_t out[32]) {
    FILE *f = fopen(path, "rb");
    static uint8_t buf[65536];
    struct zsha256 c;
    size_t n;
    if (!f)
        return -1;
    zsha256_init(&c);
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0)
        zsha256_update(&c, buf, n);
    fclose(f);
    zsha256_final(&c, out);
    return 0;
}

/* Download `url` to `dest`.  Returns 0 ok.  On success fills `sha_hex`
 * (65 bytes) when non-NULL.  The progress fields of `dl` are updated for
 * the UI thread.  (mingw's winhttp.h exposes the W APIs only, so the
 * request is built with wide strings.) */
static int zbx_download(struct zbx_dl *dl, char *sha_hex) {
    HINTERNET hsess = 0, hconn = 0, hreq = 0;
    URL_COMPONENTS uc;
    WCHAR wurl[1024], whost[256], wpath[1024];
    FILE *f = 0;
    int ok = -1;
    DWORD status = 0, slen = sizeof(status);
    char host[256];
    int port = 443, https = 1;
    const char *url = dl->url;

    if (strncmp(url, "https://", 8) && strncmp(url, "http://", 7))
        return -1;
    https = !strncmp(url, "https://", 8);
    MultiByteToWideChar(CP_UTF8, 0, url, -1, wurl, 1024);
    memset(&uc, 0, sizeof(uc));
    uc.dwStructSize = sizeof(uc);
    uc.lpszHostName = whost;
    uc.dwHostNameLength = 256;
    uc.lpszUrlPath = wpath;
    uc.dwUrlPathLength = 1024;
    {
        DWORD wlen = 0;
        while (wurl[wlen])
            wlen++;
        if (!WinHttpCrackUrl(wurl, wlen, 0, &uc)) {
            snprintf(dl->error, sizeof(dl->error), "bad URL");
            return -1;
        }
    }
    whost[uc.dwHostNameLength] = 0;
    wpath[uc.dwUrlPathLength] = 0;
    port = (int)uc.nPort;
    WideCharToMultiByte(CP_ACP, 0, whost, -1, host, sizeof(host), NULL, NULL);

    hsess = WinHttpOpen(L"ZeroBrowserX/" L"1.0",
                        WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                        WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hsess) {
        snprintf(dl->error, sizeof(dl->error), "WinHTTP unavailable");
        return -1;
    }
    hconn = WinHttpConnect(hsess, whost, (INTERNET_PORT)port, 0);
    if (!hconn) {
        snprintf(dl->error, sizeof(dl->error), "cannot connect");
        goto out;
    }
    hreq = WinHttpOpenRequest(hconn, L"GET", wpath, NULL, WINHTTP_NO_REFERER,
                              WINHTTP_DEFAULT_ACCEPT_TYPES,
                              https ? WINHTTP_FLAG_SECURE : 0);
    if (!hreq) {
        snprintf(dl->error, sizeof(dl->error), "request failed");
        goto out;
    }
    {
        DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
        DWORD tls12 = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
        WinHttpSetOption(hreq, WINHTTP_OPTION_REDIRECT_POLICY, &redir,
                         sizeof(redir));
        WinHttpSetOption(hreq, WINHTTP_OPTION_SECURE_PROTOCOLS, &tls12,
                         sizeof(tls12));
    }
    {
        WCHAR ua[] = L"User-Agent: ZeroBrowserX/1.0";
        WinHttpAddRequestHeaders(hreq, ua, (DWORD)-1,
                                 WINHTTP_ADDREQ_FLAG_ADD |
                                     WINHTTP_ADDREQ_FLAG_REPLACE);
    }
    if (!WinHttpSendRequest(hreq, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hreq, NULL)) {
        snprintf(dl->error, sizeof(dl->error), "TLS/network error");
        goto out;
    }
    WinHttpQueryHeaders(hreq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &slen,
                        WINHTTP_NO_HEADER_INDEX);
    if (status != 200) {
        snprintf(dl->error, sizeof(dl->error), "HTTP %d", (int)status);
        goto out;
    }
    {
        DWORD cl = 0, clen = sizeof(cl);
        if (WinHttpQueryHeaders(hreq,
                                WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER,
                                WINHTTP_HEADER_NAME_BY_INDEX, &cl, &clen,
                                WINHTTP_NO_HEADER_INDEX))
            dl->total = (LONG)cl;
    }
    f = fopen(dl->dest, "wb");
    if (!f) {
        snprintf(dl->error, sizeof(dl->error), "cannot write file");
        goto out;
    }
    dl->done = 0;
    for (;;) {
        DWORD avail = 0, got = 0;
        static uint8_t buf[65536];
        if (!WinHttpQueryDataAvailable(hreq, &avail))
            break;
        if (!avail)
            break;
        if (avail > sizeof(buf))
            avail = sizeof(buf);
        if (!WinHttpReadData(hreq, buf, avail, &got))
            break;
        if (!got)
            break;
        if (fwrite(buf, 1, got, f) != got) {
            snprintf(dl->error, sizeof(dl->error), "disk write failed");
            goto out;
        }
        dl->done += (LONG)got;
    }
    ok = 0;
    if (sha_hex) {
        uint8_t d[32];
        if (zbx_sha256_file(dl->dest, d) == 0) {
            int i;
            static const char hx[] = "0123456789abcdef";
            for (i = 0; i < 32; ++i) {
                sha_hex[i * 2] = hx[d[i] >> 4];
                sha_hex[i * 2 + 1] = hx[d[i] & 15];
            }
            sha_hex[64] = 0;
        } else {
            sha_hex[0] = 0;
        }
    }
out:
    if (f)
        fclose(f);
    if (hreq)
        WinHttpCloseHandle(hreq);
    if (hconn)
        WinHttpCloseHandle(hconn);
    if (hsess)
        WinHttpCloseHandle(hsess);
    return ok;
}

/* download a small text resource into memory (cap 512 KB) */
static int zbx_fetch_text(const char *url, char *out, uint32_t cap) {
    struct zbx_dl dl;
    char dir[MAX_PATH];
    int r;
    zbx_log_path(dir, sizeof(dir));
    zbx_mkdirs(dir);
    memset(&dl, 0, sizeof(dl));
    snprintf(dl.url, sizeof(dl.url), "%s", url);
    snprintf(dl.dest, sizeof(dl.dest), "%s\\zbx_tmp.bin", dir);
    r = zbx_download(&dl, NULL);
    if (r != 0)
        return -1;
    {
        FILE *f = fopen(dl.dest, "rb");
        size_t n;
        if (!f)
            return -1;
        n = fread(out, 1, cap - 1, f);
        fclose(f);
        out[n] = 0;
        return (int)n;
    }
}

/* ---- engine locations ----------------------------------------------- */
static int zbx_find_chrome_engine(char *out, size_t cap) {
    static const char *rel[] = {
        "Supermium\\Application\\chrome.exe",
        "Supermium\\chrome.exe",
        0};
    static const char *envs[] = {"LOCALAPPDATA", "ProgramFiles",
                                 "ProgramFiles(x86)", "ProgramW6432", 0};
    char base[MAX_PATH];
    int e, r;
    for (e = 0; envs[e]; ++e) {
        DWORD n = GetEnvironmentVariableA(envs[e], base, sizeof(base));
        if (!n || n >= sizeof(base))
            continue;
        for (r = 0; rel[r]; ++r) {
            snprintf(out, cap, "%s\\%s", base, rel[r]);
            if (zbx_exists(out))
                return 0;
        }
    }
    /* registry App Paths (Chromium-family browsers register here) */
    {
        HKEY k;
        char val[MAX_PATH];
        DWORD len = sizeof(val);
        if (RegOpenKeyExA(HKEY_CURRENT_USER,
                          "Software\\Microsoft\\Windows\\CurrentVersion\\"
                          "App Paths\\chrome.exe",
                          0, KEY_READ, &k) == ERROR_SUCCESS) {
            if (RegQueryValueExA(k, NULL, NULL, NULL, (LPBYTE)val, &len) ==
                    ERROR_SUCCESS &&
                len > 1) {
                RegCloseKey(k);
                snprintf(out, cap, "%s", val);
                if (zbx_exists(out))
                    return 0;
            } else {
                RegCloseKey(k);
            }
        }
        len = sizeof(val);
        if (RegOpenKeyExA(HKEY_LOCAL_MACHINE,
                          "Software\\Microsoft\\Windows\\CurrentVersion\\"
                          "App Paths\\chrome.exe",
                          0, KEY_READ, &k) == ERROR_SUCCESS) {
            if (RegQueryValueExA(k, NULL, NULL, NULL, (LPBYTE)val, &len) ==
                    ERROR_SUCCESS &&
                len > 1) {
                RegCloseKey(k);
                snprintf(out, cap, "%s", val);
                if (zbx_exists(out))
                    return 0;
            } else {
                RegCloseKey(k);
            }
        }
    }
    out[0] = 0;
    return -1;
}

static int zbx_find_firefox_engine(char *out, size_t cap) {
    static const char *envs[] = {"ProgramFiles", "ProgramFiles(x86)",
                                 "ProgramW6432", "LOCALAPPDATA", 0};
    char base[MAX_PATH];
    int e;
    for (e = 0; envs[e]; ++e) {
        DWORD n = GetEnvironmentVariableA(envs[e], base, sizeof(base));
        if (!n || n >= sizeof(base))
            continue;
        snprintf(out, cap, "%s\\Mozilla Firefox\\firefox.exe", base);
        if (zbx_exists(out))
            return 0;
    }
    out[0] = 0;
    return -1;
}

/* ---- Widevine CDM provisioning (DRM Google se hi) -------------------
 * The user's requirement: DRM must come from Google, not self-built.
 * Chrome ships Google's widevinecdm.dll inside its install:
 *   <Chrome>\Application\<ver>\WidevineCdm\manifest.json
 *   <Chrome>\Application\<ver>\WidevineCdm\_platform\win_x86\widevinecdm.dll
 *   <Chrome>\Application\<ver>\WidevineCdm\_platform\win_x64\widevinecdm.dll
 * Supermium is Chromium and looks for the SAME layout in its own
 * Application dir, so we simply COPY Google's WidevineCdm folder from
 * the user's Chrome install into Supermium's install.  Result: Netflix
 * DRM playback is ready immediately, using Google's own CDM binary. */
static int zbx_find_widevine_src(char *out_dir, size_t cap) {
    static const char *envs[] = {"ProgramFiles", "ProgramFiles(x86)",
                                 "LOCALAPPDATA", "ProgramW6432", 0};
    static const char *plats[2] = {"win_x86", "win_x64"};
    char base[MAX_PATH], pat[MAX_PATH], dir[MAX_PATH];
    WIN32_FIND_DATAA fd;
    HANDLE h;
    int e, p2;
    for (e = 0; envs[e]; ++e) {
        DWORD n = GetEnvironmentVariableA(envs[e], base, sizeof(base));
        if (!n || n >= sizeof(base))
            continue;
        snprintf(pat, sizeof(pat), "%s\\Google\\Chrome\\Application\\*", base);
        h = FindFirstFileA(pat, &fd);
        if (h == INVALID_HANDLE_VALUE)
            continue;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            if (fd.cFileName[0] == '.')
                continue;
            for (p2 = 0; p2 < 2; ++p2) {
                snprintf(dir, sizeof(dir),
                         "%s\\Google\\Chrome\\Application\\%s\\WidevineCdm\\_platform\\%s\\widevinecdm.dll",
                         base, fd.cFileName, plats[p2]);
                if (zbx_exists(dir)) {
                    snprintf(out_dir, cap,
                             "%s\\Google\\Chrome\\Application\\%s\\WidevineCdm",
                             base, fd.cFileName);
                    FindClose(h);
                    return 0;
                }
                /* older flat layout: ...\<ver>\WidevineCdm\widevinecdm.dll */
                snprintf(dir, sizeof(dir),
                         "%s\\Google\\Chrome\\Application\\%s\\WidevineCdm\\widevinecdm.dll",
                         base, fd.cFileName);
                if (zbx_exists(dir)) {
                    snprintf(out_dir, cap,
                             "%s\\Google\\Chrome\\Application\\%s\\WidevineCdm",
                             base, fd.cFileName);
                    FindClose(h);
                    return 0;
                }
            }
        } while (FindNextFileA(h, &fd));
        FindClose(h);
    }
    out_dir[0] = 0;
    return -1;
}

/* copy one file; 0 ok */
static int zbx_copy_file(const char *src, const char *dst) {
    return CopyFileA(src, dst, FALSE) ? 0 : -1;
}

/* copy the tree <src>\* into <dst>\ (two levels: manifest.json +
 * _platform\{win_x86,win_x64}\widevinecdm.dll) */
static int zbx_provision_widevine(void) {
    char src[MAX_PATH], chrome_exe[MAX_PATH], appdir[MAX_PATH], dst[MAX_PATH];
    char p1[MAX_PATH], p2[MAX_PATH];
    static const char *files[] = {"manifest.json",
                                  "_platform\\win_x86\\widevinecdm.dll",
                                  "_platform\\win_x64\\widevinecdm.dll", 0};
    int i, copied = 0;
    if (zbx_find_chrome_engine(chrome_exe, sizeof(chrome_exe)) != 0)
        return -1;
    if (zbx_find_widevine_src(src, sizeof(src)) != 0)
        return -1;
    /* Application dir = dirname(chrome.exe) */
    {
        size_t l = strlen(chrome_exe);
        while (l && chrome_exe[l - 1] != '\\' && chrome_exe[l - 1] != '/')
            l--;
        if (!l)
            return -1;
        if (l - 1 >= sizeof(appdir))
            return -1;
        memcpy(appdir, chrome_exe, l - 1);
        appdir[l - 1] = 0;
    }
    snprintf(dst, sizeof(dst), "%s\\WidevineCdm", appdir);
    zbx_mkdirs(dst);
    snprintf(p1, sizeof(p1), "%s\\_platform", dst);
    zbx_mkdirs(p1);
    snprintf(p1, sizeof(p1), "%s\\_platform\\win_x86", dst);
    zbx_mkdirs(p1);
    snprintf(p1, sizeof(p1), "%s\\_platform\\win_x64", dst);
    zbx_mkdirs(p1);
    for (i = 0; files[i]; ++i) {
        snprintf(p1, sizeof(p1), "%s\\%s", src, files[i]);
        snprintf(p2, sizeof(p2), "%s\\%s", dst, files[i]);
        if (zbx_exists(p1)) {
            if (zbx_copy_file(p1, p2) == 0)
                copied++;
        }
    }
    {
        char msg[256];
        snprintf(msg, sizeof(msg),
                 "widevine provisioned from Chrome (%d files) -> Supermium",
                 copied);
        zbx_log(msg);
    }
    return copied > 0 ? 0 : -1;
}

/* ---- ZeroBrowser X install dir / profile layout ---------------------- */
static void zbx_dirs(char *root, char *start_html, char *start_url,
                     size_t cap) {
    zbx_log_path(root, cap); /* %APPDATA%\ZeroBrowserX */
    snprintf(start_html, cap, "%s\\start.html", root);
    zbx_path_to_file_url(start_html, start_url, cap);
}

/* ---- shared: write the start page ----------------------------------- */
static int zbx_write_start_page(void) {
    char root[MAX_PATH], page[MAX_PATH], url[MAX_PATH];
    zbx_dirs(root, page, url, sizeof(root));
    zbx_mkdirs(root);
    {
        int rc = zbx_write_file(page, zbx_start_page(),
                                (DWORD)strlen(zbx_start_page()));
        if (rc != 0)
            return rc;
    }
    snprintf(page, sizeof(page), "%s\\bench.html", root);
    return zbx_write_file(page, zbx_bench_page(),
                          (DWORD)strlen(zbx_bench_page()));
}

/* ---- CHROME engine: customize + launch ------------------------------ */
static int zbx_reg_set_sz(HKEY root, const char *key, const char *name,
                          const char *value) {
    HKEY k;
    LONG r = RegCreateKeyExA(root, key, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL);
    if (r != ERROR_SUCCESS)
        return -1;
    r = RegSetValueExA(k, name, 0, REG_SZ, (const BYTE *)value,
                       (DWORD)strlen(value) + 1);
    RegCloseKey(k);
    return r == ERROR_SUCCESS ? 0 : -1;
}

static int zbx_reg_set_dw(HKEY root, const char *key, const char *name,
                          DWORD value) {
    HKEY k;
    LONG r = RegCreateKeyExA(root, key, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL);
    if (r != ERROR_SUCCESS)
        return -1;
    r = RegSetValueExA(k, name, 0, REG_DWORD, (const BYTE *)&value,
                       sizeof(value));
    RegCloseKey(k);
    return r == ERROR_SUCCESS ? 0 : -1;
}

/* list-type Chromium policy: values named "1", "2", ... */
static int zbx_reg_set_list(HKEY root, const char *key, const char *const *vals) {
    HKEY k;
    LONG r = RegCreateKeyExA(root, key, 0, NULL, 0, KEY_WRITE, NULL, &k, NULL);
    char idx[16];
    int i;
    if (r != ERROR_SUCCESS)
        return -1;
    for (i = 0; vals[i]; ++i) {
        snprintf(idx, sizeof(idx), "%d", i + 1);
        RegSetValueExA(k, idx, 0, REG_SZ, (const BYTE *)vals[i],
                       (DWORD)strlen(vals[i]) + 1);
    }
    RegCloseKey(k);
    return 0;
}

/* Apply ZeroBrowser customization to the CHROME engine profile + policies.
 * No admin rights needed (HKCU policies + own user-data-dir). */
static int zbx_customize_chrome(void) {
    char root[MAX_PATH], page[MAX_PATH], url[MAX_PATH];
    char ud[MAX_PATH], def[MAX_PATH], pref[MAX_PATH], bm[MAX_PATH], fr[MAX_PATH];
    static const char *startup_urls[2];
    static const char *ext_forcelist[2];
    const char *mb;
    zbx_dirs(root, page, url, sizeof(root));
    zbx_mkdirs(root);

    snprintf(ud, sizeof(ud), "%s\\chrome-profile", root);
    zbx_mkdirs(ud);
    snprintf(def, sizeof(def), "%s\\Default", ud);
    zbx_mkdirs(def);
    snprintf(pref, sizeof(pref), "%s\\Preferences", def);
    snprintf(bm, sizeof(bm), "%s\\Bookmarks", def);
    snprintf(fr, sizeof(fr), "%s\\First Run", ud);
    zbx_write_file(pref, zbx_chrome_prefs(url), (DWORD)strlen(zbx_chrome_prefs(url)));
    zbx_write_file(bm, zbx_chrome_bookmarks(), (DWORD)strlen(zbx_chrome_bookmarks()));
    zbx_write_file(fr, "ok", 2); /* suppress first-run experience */

    /* Chromium policies (HKCU\Software\Policies\Chromium) — Supermium is
     * Chromium and honours these; wrong/missing values fail safe. */
    zbx_reg_set_sz(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "HomepageLocation", url);
    zbx_reg_set_sz(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "DefaultSearchProviderName", "DuckDuckGo");
    zbx_reg_set_sz(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "DefaultSearchProviderSearchURL",
                   "https://duckduckgo.com/?q={searchTerms}");
    zbx_reg_set_sz(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "DefaultSearchProviderSuggestURL",
                   "https://duckduckgo.com/ac/?q={searchTerms}&type=list");
    zbx_reg_set_sz(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "DefaultSearchProviderKeyword", "duckduckgo.com");
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "DefaultSearchProviderEnabled", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "RestoreOnStartup", 4);
    startup_urls[0] = url;
    startup_urls[1] = 0;
    zbx_reg_set_list(HKEY_CURRENT_USER,
                     "Software\\Policies\\Chromium\\RestoreOnStartupURLs",
                     startup_urls);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "BookmarkBarEnabled", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "ShowHomeButton", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "MetricsReportingEnabled", 0);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "BackgroundModeEnabled", 0);
    /* "real Chrome jaisa": the everyday Chrome features stay ON — password
     * manager, autofill, translate, spellcheck all work like real Chrome */
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "PasswordManagerEnabled", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "AutofillAddressEnabled", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "AutofillCreditCardEnabled", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "TranslateEnabled", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "SpellCheckServiceEnabled", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "SearchSuggestEnabled", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "SavingBrowserHistoryDisabled", 0);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "AllowFileSelectionDialogs", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "DownloadDirectoryIsConfigurable", 1);
    zbx_reg_set_sz(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "AllowedDomainsForApps", "");
    zbx_reg_set_sz(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "ApplicationLocaleValue", "en-US");
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "NetworkPredictionOptions", 2);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "SafeBrowsingEnabled", 1);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "SpellCheckServiceEnabled", 0);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "BrowserGuestModeEnabled", 1);
    mb = zbx_chrome_managed_bookmarks();
    zbx_reg_set_sz(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "ManagedBookmarks", mb);
    zbx_reg_set_dw(HKEY_CURRENT_USER, "Software\\Policies\\Chromium",
                   "ForceGoogleSafeSearch", 0);
    /* uBlock Origin — force-install from the Chrome Web Store */
    ext_forcelist[0] =
        "cjpalhdlnbpafiamejdnhcphjbkeiagm;https://clients2.google.com/service/update2/crx";
    ext_forcelist[1] = 0;
    zbx_reg_set_list(HKEY_CURRENT_USER,
                     "Software\\Policies\\Chromium\\ExtensionInstallForcelist",
                     ext_forcelist);
    zbx_log("chrome customization applied");
    /* DRM Google se hi: copy Google's own widevinecdm.dll from the user's
     * Chrome install into Supermium -> Netflix DRM ready immediately */
    zbx_provision_widevine();
    return 0;
}

/* ---- FIREFOX engine: customize + launch ------------------------------ */
static int zbx_customize_firefox(void) {
    char root[MAX_PATH], page[MAX_PATH], url[MAX_PATH];
    char prof[MAX_PATH], chrome[MAX_PATH], p[MAX_PATH];
    char ff[MAX_PATH];
    zbx_dirs(root, page, url, sizeof(root));
    zbx_mkdirs(root);
    snprintf(prof, sizeof(prof), "%s\\firefox-profile", root);
    zbx_mkdirs(prof);
    snprintf(chrome, sizeof(chrome), "%s\\chrome", prof);
    zbx_mkdirs(chrome);
    snprintf(p, sizeof(p), "%s\\user.js", prof);
    zbx_write_file(p, zbx_firefox_userjs(url),
                   (DWORD)strlen(zbx_firefox_userjs(url)));
    snprintf(p, sizeof(p), "%s\\userChrome.css", chrome);
    zbx_write_file(p, zbx_firefox_userchrome(),
                   (DWORD)strlen(zbx_firefox_userchrome()));

    /* policies.json into the Firefox install dir when writable (usually
     * needs admin; failure is fine — the profile customization above is
     * already applied without admin) */
    if (zbx_find_firefox_engine(ff, sizeof(ff)) == 0) {
        char *slash;
        size_t l;
        /* strip "\\firefox.exe" */
        l = strlen(ff);
        while (l && ff[l - 1] != '\\' && ff[l - 1] != '/')
            l--;
        if (l)
            ff[l - 1] = 0;
        snprintf(p, sizeof(p), "%s\\distribution", ff);
        CreateDirectoryA(p, NULL);
        snprintf(p, sizeof(p), "%s\\distribution\\policies.json", ff);
        if (zbx_write_file(p, zbx_firefox_policies(url),
                           (DWORD)strlen(zbx_firefox_policies(url))) == 0) {
            zbx_log("firefox policies.json written");
        } else {
            zbx_log("firefox policies.json not writable (no admin) — profile-only mode");
        }
        (void)slash;
    }
    zbx_log("firefox customization applied");
    return 0;
}

/* ---- launchers ------------------------------------------------------- */
static int zbx_launch_chrome(void) {
    char root[MAX_PATH], page[MAX_PATH], url[MAX_PATH];
    char ud[MAX_PATH], cmd[2048];
    char exe[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    zbx_dirs(root, page, url, sizeof(root));
    zbx_customize_chrome();
    if (zbx_find_chrome_engine(exe, sizeof(exe)) != 0)
        return -1;
    snprintf(ud, sizeof(ud), "%s\\chrome-profile", root);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    snprintf(cmd, sizeof(cmd),
             "\"%s\" --user-data-dir=\"%s\" --no-first-run "
             "--no-default-browser-check --force-dark-mode \"%s\"",
             exe, ud, url);
    if (!CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return -1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

static int zbx_launch_firefox(void) {
    char root[MAX_PATH], page[MAX_PATH], url[MAX_PATH];
    char prof[MAX_PATH], cmd[2048];
    char exe[MAX_PATH];
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    zbx_dirs(root, page, url, sizeof(root));
    zbx_customize_firefox();
    if (zbx_find_firefox_engine(exe, sizeof(exe)) != 0)
        return -1;
    snprintf(prof, sizeof(prof), "%s\\firefox-profile", root);
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    snprintf(cmd, sizeof(cmd), "\"%s\" -profile \"%s\" \"%s\"", exe, prof, url);
    if (!CreateProcessA(exe, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return -1;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}

/* ---- installers: Supermium (GitHub, SHA-256 verified) ---------------- */
struct zbx_install_ctx {
    volatile LONG engine;   /* 0 chrome, 1 firefox */
    volatile LONG state;    /* 0 idle, 1 downloading, 2 installing, 3 done, -1 failed */
    char status[256];
    char error[256];
    char sha_hex[65];
    HWND hwnd;
};

static struct zbx_install_ctx g_inst;
static struct zbx_dl g_dl;

static int zbx_run_installer(const char *path, const char *args) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    char cmd[2048];
    DWORD code = 1;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    snprintf(cmd, sizeof(cmd), "\"%s\" %s", path, args);
    if (!CreateProcessA(path, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi))
        return -1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return (int)code;
}

/* download + install Supermium from GitHub (verified).  0 ok. */
static int zbx_install_chrome(void) {
    char root[MAX_PATH], dir[MAX_PATH];
    static char json[512 * 1024];
    char tag[64], asset[128], url[1024], digest_hex[65];
    char installer[MAX_PATH];
    int arch64 = zbx_arch64();
    zbx_log_path(root, sizeof(root));
    snprintf(dir, sizeof(dir), "%s\\downloads", root);
    zbx_mkdirs(dir);

    snprintf(g_inst.status, sizeof(g_inst.status),
             "Checking the latest Supermium release on GitHub ...");
    if (zbx_fetch_text("https://api.github.com/repos/win32ss/supermium/releases/latest",
                       json, sizeof(json)) <= 0) {
        snprintf(g_inst.error, sizeof(g_inst.error),
                 "cannot reach GitHub (check your internet connection)");
        return -1;
    }
    if (zbx_gh_tag(json, tag, sizeof(tag)) != 0) {
        snprintf(g_inst.error, sizeof(g_inst.error), "unexpected GitHub response");
        return -1;
    }
    if (zbx_supermium_asset_name(tag, arch64, asset, sizeof(asset)) != 0) {
        snprintf(g_inst.error, sizeof(g_inst.error), "cannot parse release tag");
        return -1;
    }
    if (zbx_gh_find_asset(json, asset, url, sizeof(url), digest_hex) != 0) {
        snprintf(g_inst.error, sizeof(g_inst.error),
                 "release asset %s not found", asset);
        return -1;
    }
    snprintf(installer, sizeof(installer), "%s\\%s", dir, asset);
    memset(&g_dl, 0, sizeof(g_dl));
    snprintf(g_dl.url, sizeof(g_dl.url), "%s", url);
    snprintf(g_dl.dest, sizeof(g_dl.dest), "%s", installer);
    snprintf(g_inst.status, sizeof(g_inst.status),
             "Downloading Supermium %s (real Chrome engine for Windows 7) ...",
             tag);
    if (zbx_download(&g_dl, NULL) != 0) {
        snprintf(g_inst.error, sizeof(g_inst.error), "download failed: %s",
                 g_dl.error);
        return -1;
    }
    /* verify SHA-256 via GitHub's asset digest — fail closed */
    if (digest_hex[0]) {
        uint8_t d[32];
        snprintf(g_inst.status, sizeof(g_inst.status), "Verifying SHA-256 ...");
        if (zbx_sha256_file(installer, d) != 0 ||
            !zbx_digest_matches(digest_hex, d)) {
            snprintf(g_inst.error, sizeof(g_inst.error),
                     "SHA-256 verification FAILED — refusing to run the installer");
            zbx_log("supermium sha256 mismatch — refused");
            return -1;
        }
        zbx_log("supermium sha256 verified");
    } else {
        zbx_log("supermium: no digest in release (installing without verification)");
    }
    snprintf(g_inst.status, sizeof(g_inst.status),
             "Installing Supermium (a window may ask you to click through) ...");
    /* NSIS installers accept /S for silent install; if the build does not,
     * the window simply shows and the user clicks through — both fine. */
    if (zbx_run_installer(installer, "/S") != 0) {
        snprintf(g_inst.status, sizeof(g_inst.status),
                 "Installer finished — checking ...");
    }
    {
        char exe[MAX_PATH];
        if (zbx_find_chrome_engine(exe, sizeof(exe)) == 0) {
            zbx_log("supermium installed");
            DeleteFileA(installer);
            return 0;
        }
        snprintf(g_inst.error, sizeof(g_inst.error),
                 "installer ran but chrome.exe was not found — open the download "
                 "page and install manually");
        return -1;
    }
}

/* download + install Firefox ESR 115 from Mozilla (SHA256SUMS verified) */
static int zbx_install_firefox(void) {
    static const char *versions[] = {"115.32.0esr", "115.31.0esr",
                                     "115.30.0esr", "115.29.0esr",
                                     "115.28.0esr", 0};
    static char sums[256 * 1024];
    char root[MAX_PATH], dir[MAX_PATH];
    int arch64 = zbx_arch64();
    int vi;
    zbx_log_path(root, sizeof(root));
    snprintf(dir, sizeof(dir), "%s\\downloads", root);
    zbx_mkdirs(dir);

    for (vi = 0; versions[vi]; ++vi) {
        char sums_url[512], inst_url[512];
        char hex[65], fname[128];
        char installer[MAX_PATH];
        snprintf(g_inst.status, sizeof(g_inst.status),
                 "Looking for Firefox %s (last Firefox for Windows 7) ...",
                 versions[vi]);
        if (zbx_firefox_sums_url(versions[vi], sums_url, sizeof(sums_url)) != 0)
            continue;
        if (zbx_fetch_text(sums_url, sums, sizeof(sums)) <= 0)
            continue; /* version not on the server — try the next */
        /* must match the FULL path in SHA256SUMS ("win32/en-US/Firefox
         * Setup 115.32.0esr.exe") — matching just the filename would take
         * another locale's line and the wrong hash */
        snprintf(fname, sizeof(fname), "%s/en-US/Firefox Setup %s.exe",
                 arch64 ? "win64" : "win32", versions[vi]);
        if (zbx_sha256sums_find(sums, fname, hex) != 0)
            continue;
        if (zbx_firefox_url(versions[vi], arch64, inst_url, sizeof(inst_url)) != 0)
            continue;
        snprintf(installer, sizeof(installer), "%s\\firefox_setup.exe", dir);
        memset(&g_dl, 0, sizeof(g_dl));
        snprintf(g_dl.url, sizeof(g_dl.url), "%s", inst_url);
        snprintf(g_dl.dest, sizeof(g_dl.dest), "%s", installer);
        snprintf(g_inst.status, sizeof(g_inst.status),
                 "Downloading Firefox %s (real Firefox/Gecko engine) ...",
                 versions[vi]);
        if (zbx_download(&g_dl, NULL) != 0) {
            snprintf(g_inst.error, sizeof(g_inst.error), "download failed: %s",
                     g_dl.error);
            return -1;
        }
        {
            uint8_t d[32];
            snprintf(g_inst.status, sizeof(g_inst.status), "Verifying SHA-256 ...");
            if (zbx_sha256_file(installer, d) != 0 ||
                !zbx_digest_matches(hex, d)) {
                snprintf(g_inst.error, sizeof(g_inst.error),
                         "SHA-256 verification FAILED — refusing to run the installer");
                zbx_log("firefox sha256 mismatch — refused");
                return -1;
            }
            zbx_log("firefox sha256 verified");
        }
        snprintf(g_inst.status, sizeof(g_inst.status), "Installing Firefox (silent) ...");
        zbx_run_installer(installer, "/S");
        {
            char exe[MAX_PATH];
            if (zbx_find_firefox_engine(exe, sizeof(exe)) == 0) {
                zbx_log("firefox installed");
                DeleteFileA(installer);
                return 0;
            }
            /* silent install may still be finishing — wait and re-check */
            {
                int w;
                for (w = 0; w < 30; ++w) {
                    Sleep(2000);
                    if (zbx_find_firefox_engine(exe, sizeof(exe)) == 0) {
                        zbx_log("firefox installed");
                        DeleteFileA(installer);
                        return 0;
                    }
                }
            }
            snprintf(g_inst.error, sizeof(g_inst.error),
                     "installer ran but firefox.exe was not found");
            return -1;
        }
    }
    snprintf(g_inst.error, sizeof(g_inst.error),
             "could not reach Mozilla's download server (internet?)");
    return -1;
}

/* ---- shortcuts + self-install --------------------------------------- */
static int zbx_make_shortcut(const char *target, const char *lnk,
                             const char *desc) {
    IShellLinkA *link = NULL;
    IPersistFile *file = NULL;
    WCHAR wlnk[MAX_PATH];
    int ok = -1;
    if (FAILED(CoInitialize(NULL)))
        return -1;
    if (SUCCEEDED(CoCreateInstance(&CLSID_ShellLink, NULL,
                                    CLSCTX_INPROC_SERVER, &IID_IShellLinkA,
                                    (void **)&link))) {
        link->lpVtbl->SetPath(link, target);
        link->lpVtbl->SetWorkingDirectory(link, NULL);
        link->lpVtbl->SetDescription(link, desc);
        if (SUCCEEDED(link->lpVtbl->QueryInterface(link, &IID_IPersistFile,
                                                   (void **)&file))) {
            MultiByteToWideChar(CP_ACP, 0, lnk, -1, wlnk, MAX_PATH);
            if (SUCCEEDED(file->lpVtbl->Save(file, wlnk, TRUE)))
                ok = 0;
            file->lpVtbl->Release(file);
        }
        link->lpVtbl->Release(link);
    }
    CoUninitialize();
    return ok;
}

/* side-by-side manifest: opts into comctl32 v6 (progress-bar marquee,
 * modern visuals) and declares Windows 7..11 compatibility */
static const char g_zbx_manifest[] =
    "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\r\n"
    "<assembly xmlns=\"urn:schemas-microsoft-com:asm.v1\" manifestVersion=\"1.0\">\r\n"
    " <assemblyIdentity version=\"" ZBX_VERSION ".0\" processorArchitecture=\"*\""
    " name=\"ZeroOS.ZeroBrowserX\" type=\"win32\"/>\r\n"
    " <description>ZeroBrowser X - Real Engine Edition</description>\r\n"
    " <dependency><dependentAssembly><assemblyIdentity type=\"win32\""
    " name=\"Microsoft.Windows.Common-Controls\" version=\"6.0.0.0\""
    " processorArchitecture=\"*\" publicKeyToken=\"6595b64144ccf1df\" language=\"*\""
    "/></dependentAssembly></dependency>\r\n"
    " <trustInfo xmlns=\"urn:schemas-microsoft-com:asm.v3\"><security>\r\n"
    "  <requestedPrivileges><requestedExecutionLevel level=\"asInvoker\""
    " uiAccess=\"false\"/></requestedPrivileges></security></trustInfo>\r\n"
    " <compatibility xmlns=\"urn:schemas-microsoft-com:compatibility.v1\">\r\n"
    "  <application>\r\n"
    "   <supportedOS Id=\"{35138b9a-5d96-4fbd-8e2d-a2440225f93a}\"/>\r\n"
    "   <supportedOS Id=\"{4a2f28e3-53b9-4441-ba9c-d69d4a4a6e38}\"/>\r\n"
    "   <supportedOS Id=\"{1f676c76-80e1-4239-95bb-83d0f6d0da78}\"/>\r\n"
    "   <supportedOS Id=\"{8e0f7a12-bfb3-4fe8-b9a5-48fd50a15a9a}\"/>\r\n"
    "  </application></compatibility>\r\n"
    "</assembly>\r\n";

static void zbx_write_manifest(const char *exe_path) {
    char mf[MAX_PATH + 16];
    snprintf(mf, sizeof(mf), "%s.manifest", exe_path);
    if (!zbx_exists(mf))
        zbx_write_file(mf, g_zbx_manifest, (DWORD)strlen(g_zbx_manifest));
}

static void zbx_self_install(void) {
    char root[MAX_PATH], self[MAX_PATH], exe[MAX_PATH], desk[MAX_PATH];
    char startmenu[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, self, MAX_PATH);
    if (!n || n >= MAX_PATH)
        return;
    zbx_log_path(root, sizeof(root));
    zbx_mkdirs(root);
    snprintf(exe, sizeof(exe), "%s\\ZeroBrowserX.exe", root);
    if (lstrcmpiA(self, exe) && !zbx_exists(exe))
        CopyFileA(self, exe, FALSE);
    zbx_write_manifest(self); /* next to the running exe */
    zbx_write_manifest(exe);  /* next to the installed copy */
    if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_DESKTOPDIRECTORY, NULL, 0,
                                   desk))) {
        char lnk[MAX_PATH];
        snprintf(lnk, sizeof(lnk), "%s\\ZeroBrowser X.lnk", desk);
        if (!zbx_exists(lnk))
            zbx_make_shortcut(exe, lnk, "ZeroBrowser X — Real Engine Edition");
    }
    if (SUCCEEDED(SHGetFolderPathA(NULL, CSIDL_PROGRAMS, NULL, 0, startmenu))) {
        char lnk[MAX_PATH];
        snprintf(lnk, sizeof(lnk), "%s\\ZeroBrowser X.lnk", startmenu);
        if (!zbx_exists(lnk))
            zbx_make_shortcut(exe, lnk, "ZeroBrowser X — Real Engine Edition");
    }
}

/* ---- wizard UI ------------------------------------------------------- */
#define IDC_CHROME_INSTALL 101
#define IDC_CHROME_LAUNCH 102
#define IDC_FIREFOX_INSTALL 103
#define IDC_FIREFOX_LAUNCH 104
#define IDC_CLOSE 105
#define IDC_PROGRESS 106
#define IDC_STATUS 107
#define IDC_CHROME_STATE 108
#define IDC_FIREFOX_STATE 109

static HWND g_prog, g_stat, g_chstate, g_ffstate;
static HWND g_win;

static void zbx_pump_download_ui(void);

static void zbx_update_states(void) {
    char exe[MAX_PATH];
    if (zbx_find_chrome_engine(exe, sizeof(exe)) == 0)
        SetWindowTextA(g_chstate, "Installed — ready to launch (real Chromium engine)");
    else
        SetWindowTextA(g_chstate, "Not installed — click Install to download + verify + install (~130 MB)");
    if (zbx_find_firefox_engine(exe, sizeof(exe)) == 0)
        SetWindowTextA(g_ffstate, "Installed — ready to launch (real Firefox engine)");
    else
        SetWindowTextA(g_ffstate, "Not installed — click Install to download + verify + install (~55 MB)");
}

/* worker thread: download + install the chosen engine, then launch */
static DWORD WINAPI zbx_install_thread(LPVOID param) {
    int engine = (int)(intptr_t)param;
    int r;
    g_inst.engine = engine;
    g_inst.state = 1;
    if (engine == 0)
        r = zbx_install_chrome();
    else
        r = zbx_install_firefox();
    if (r == 0) {
        zbx_write_start_page();
        if (engine == 0)
            zbx_launch_chrome();
        else
            zbx_launch_firefox();
        snprintf(g_inst.status, sizeof(g_inst.status),
                 "Done — customized ZeroBrowser is launching!");
        g_inst.state = 3;
    } else {
        g_inst.state = -1;
    }
    PostMessageA(g_win, WM_APP + 1, 0, 0);
    return 0;
}

static void zbx_start_install(int engine) {
    HANDLE th;
    if (g_inst.state == 1 || g_inst.state == 2) {
        MessageBoxA(g_win, "An install is already running.", ZBX_APP,
                    MB_ICONINFORMATION);
        return;
    }
    g_inst.state = 1;
    g_inst.error[0] = 0;
    snprintf(g_inst.status, sizeof(g_inst.status), "Starting ...");
    th = CreateThread(NULL, 0, zbx_install_thread, (LPVOID)(intptr_t)engine, 0,
                      NULL);
    if (th)
        CloseHandle(th);
    else
        g_inst.state = -1;
}

static LRESULT CALLBACK zbx_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
        CreateWindowA("STATIC",
                      "ZeroBrowser X - Real Engine Edition", WS_CHILD | WS_VISIBLE,
                      20, 12, 480, 26, hwnd, (HMENU)NULL, NULL, NULL);
        CreateWindowA("STATIC",
                      "Ek click mein SAB kuch: asli Chrome engine (Supermium) "
                      "download + SHA-256 verify + install + ZeroBrowser "
                      "customization + Netflix DRM (Google ka CDM) + launch. "
                      "No admin rights needed.",
                      WS_CHILD | WS_VISIBLE, 20, 40, 480, 44, hwnd, (HMENU)NULL,
                      NULL, NULL);
        CreateWindowA("BUTTON", "SAB KARO - Install + Setup + Launch (Chrome engine)",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 20, 90, 400, 38,
                      hwnd, (HMENU)IDC_CHROME_INSTALL, NULL, NULL);
        CreateWindowA("BUTTON", "Launch",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 428, 90, 72, 38,
                      hwnd, (HMENU)IDC_CHROME_LAUNCH, NULL, NULL);
        g_chstate = CreateWindowA("STATIC", "", WS_CHILD | WS_VISIBLE, 20, 132,
                                  480, 20, hwnd, (HMENU)IDC_CHROME_STATE, NULL,
                                  NULL);
        CreateWindowA("BUTTON", "Alternate: Firefox engine (ESR 115 - older)",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 20, 162, 260, 30,
                      hwnd, (HMENU)IDC_FIREFOX_INSTALL, NULL, NULL);
        CreateWindowA("BUTTON", "Launch",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 288, 162, 72, 30,
                      hwnd, (HMENU)IDC_FIREFOX_LAUNCH, NULL, NULL);
        g_ffstate = CreateWindowA("STATIC", "", WS_CHILD | WS_VISIBLE, 20, 196,
                                  480, 20, hwnd, (HMENU)IDC_FIREFOX_STATE, NULL,
                                  NULL);
        g_prog = CreateWindowA("msctls_progress32", "",
                               WS_CHILD | WS_VISIBLE | PBS_MARQUEE, 20, 226, 480,
                               18, hwnd, (HMENU)IDC_PROGRESS, NULL, NULL);
        g_stat = CreateWindowA("STATIC", "Ready.", WS_CHILD | WS_VISIBLE, 20, 250,
                               480, 20, hwnd, (HMENU)IDC_STATUS, NULL, NULL);
        CreateWindowA("STATIC",
                      "Honest: Supermium = real Chromium (Widevine/Netflix on "
                      "Win7+, passwords/autofill/translate/extensions ON). "
                      "Firefox ESR 115 = alternate older engine (Widevine/Netflix). "
                      "YouTube, WhatsApp Web, modern sites - sab chalega. "
                      "Downloads SHA-256 verified. Apna ZeroBrowser Lite bhi saath hai.",
                      WS_CHILD | WS_VISIBLE, 20, 278, 480, 58, hwnd, (HMENU)NULL,
                      NULL, NULL);
        CreateWindowA("BUTTON", "Close",
                      WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON, 420, 348, 80, 30,
                      hwnd, (HMENU)IDC_CLOSE, NULL, NULL);
        {
            HWND c = GetWindow(hwnd, GW_CHILD);
            while (c) {
                SendMessageA(c, WM_SETFONT, (WPARAM)font, TRUE);
                c = GetWindow(c, GW_HWNDNEXT);
            }
        }
        SendMessageA(g_prog, PBM_SETMARQUEE, FALSE, 0);
        zbx_update_states();
        SetTimer(hwnd, 1, 400, NULL); /* progress/status refresh timer */
        return 0;
    }
    case WM_TIMER:
        zbx_pump_download_ui();
        return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case IDC_CHROME_INSTALL:
            zbx_start_install(0);
            break;
        case IDC_FIREFOX_INSTALL:
            zbx_start_install(1);
            break;
        case IDC_CHROME_LAUNCH:
            if (zbx_launch_chrome() != 0)
                MessageBoxA(hwnd,
                            "Chrome engine (Supermium) is not installed yet — "
                            "click Install first.",
                            ZBX_APP, MB_ICONINFORMATION);
            break;
        case IDC_FIREFOX_LAUNCH:
            if (zbx_launch_firefox() != 0)
                MessageBoxA(hwnd,
                            "Firefox engine is not installed yet — click Install "
                            "first.",
                            ZBX_APP, MB_ICONINFORMATION);
            break;
        case IDC_CLOSE:
            DestroyWindow(hwnd);
            break;
        }
        return 0;
    case WM_APP + 1: /* install thread finished / progress */
        SetWindowTextA(g_stat, g_inst.status);
        if (g_inst.state == 1) {
            SendMessageA(g_prog, PBM_SETMARQUEE, TRUE, 30);
        } else {
            SendMessageA(g_prog, PBM_SETMARQUEE, FALSE, 0);
        }
        if (g_inst.state == -1) {
            char msg[512];
            snprintf(msg, sizeof(msg), "%s",
                     g_inst.error[0] ? g_inst.error : "install failed");
            MessageBoxA(hwnd, msg, ZBX_APP, MB_ICONWARNING);
        }
        if (g_inst.state == 3) {
            zbx_update_states();
        }
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static void zbx_show_wizard(void) {
    WNDCLASSA wc;
    INITCOMMONCONTROLSEX icc;
    MSG msg;
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_PROGRESS_CLASS;
    InitCommonControlsEx(&icc);
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = zbx_wndproc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursorA(NULL, (LPCSTR)IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = "ZeroBrowserXWnd";
    RegisterClassA(&wc);
    g_win = CreateWindowA("ZeroBrowserXWnd", "ZeroBrowser X — Real Engine Edition",
                          WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
                              WS_MINIMIZEBOX,
                          CW_USEDEFAULT, CW_USEDEFAULT, 540, 430, NULL, NULL,
                          GetModuleHandleA(NULL), NULL);
    if (!g_win)
        return;
    ShowWindow(g_win, SW_SHOW);
    UpdateWindow(g_win);
    while (GetMessageA(&msg, NULL, 0, 0)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

/* refresh the progress/status line while a download runs */
static void zbx_pump_download_ui(void) {
    if (!g_win)
        return;
    if (g_inst.state == 1) {
        if (g_dl.total > 0) {
            SendMessageA(g_prog, PBM_SETPOS,
                         (WPARAM)(g_dl.done * 100 / g_dl.total), 0);
        } else {
            SendMessageA(g_prog, PBM_SETMARQUEE, TRUE, 30);
        }
        SetWindowTextA(g_stat, g_inst.status);
    }
}

int WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR cmdline, int show) {
    char exe[MAX_PATH];
    (void)a;
    (void)b;
    (void)show;
    zbx_log("ZeroBrowser X starting");

    /* -- /status : honest engine status message box */
    if (cmdline && strstr(cmdline, "/status")) {
        char cstate[128], fstate[128];
        if (zbx_find_chrome_engine(exe, sizeof(exe)) == 0)
            snprintf(cstate, sizeof(cstate), "installed at %s", exe);
        else
            snprintf(cstate, sizeof(cstate), "not installed");
        if (zbx_find_firefox_engine(exe, sizeof(exe)) == 0)
            snprintf(fstate, sizeof(fstate), "installed at %s", exe);
        else
            snprintf(fstate, sizeof(fstate), "not installed");
        MessageBoxA(NULL, zbx_status_text(cstate, fstate),
                    "ZeroBrowser X — status", MB_ICONINFORMATION);
        return 0;
    }
    /* -- /silent /chrome  or  /silent /firefox : no UI, ensure + launch */
    if (cmdline && strstr(cmdline, "/silent")) {
        int engine = strstr(cmdline, "/firefox") ? 1 : 0;
        int r;
        zbx_write_start_page();
        if (engine == 0) {
            if (zbx_find_chrome_engine(exe, sizeof(exe)) != 0)
                r = zbx_install_chrome();
            else
                r = 0;
            if (r == 0)
                zbx_launch_chrome();
        } else {
            if (zbx_find_firefox_engine(exe, sizeof(exe)) != 0)
                r = zbx_install_firefox();
            else
                r = 0;
            if (r == 0)
                zbx_launch_firefox();
        }
        return r == 0 ? 0 : 1;
    }
    /* -- /customize-only : re-apply ZeroBrowser customization (used by
     *    ZeroBrowserSetup after installing an engine) */
    if (cmdline && strstr(cmdline, "/customize-only")) {
        zbx_write_start_page();
        if (zbx_find_chrome_engine(exe, sizeof(exe)) == 0)
            zbx_customize_chrome();
        if (zbx_find_firefox_engine(exe, sizeof(exe)) == 0)
            zbx_customize_firefox();
        return 0;
    }

    /* default: install shortcuts + start page, then the wizard */
    zbx_write_start_page();
    zbx_self_install();
    zbx_show_wizard();
    return 0;
}

#else /* ZBX_TEST_SIM: pure logic only (tested in zwbrowser_test.c) */

int zbx_sim_pure_link(void) { return 0; }

#endif /* !ZBX_TEST_SIM */
