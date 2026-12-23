#include <assert.h>
#include <stdio.h>
#include "zshield_dns.h"

int main(void) {
    struct zshield_dns_filter f;
    zshield_dns_init(&f, 1);

    assert(zshield_dns_add_block(&f, "ads.example.com") == 0);
    assert(zshield_dns_add_block(&f, "tracker.example.net") == 0);
    assert(zshield_dns_check(&f, "ADS.EXAMPLE.COM") == ZSHIELD_BLOCK);
    assert(zshield_dns_check(&f, "zeroos.local") == ZSHIELD_PASS);

    /* Allowlist always overrides blocklist. */
    assert(zshield_dns_add_allow(&f, "ads.example.com") == 0);
    assert(zshield_dns_check(&f, "ads.example.com") == ZSHIELD_ALLOW);

    /* Disabled filter passes everything cleanly. */
    f.enabled = 0U;
    assert(zshield_dns_check(&f, "tracker.example.net") == ZSHIELD_PASS);
    assert(f.blocked_hits == 1ULL && f.allowed_hits == 1ULL && f.passed_hits == 2ULL);

    puts("zshield-dns-test: PASS");
    return 0;
}
