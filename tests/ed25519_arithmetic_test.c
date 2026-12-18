/* Deterministic sanitizer coverage for the vendored Ed25519 arithmetic.
 * Functional vectors and independent implementations remain necessary. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include "crypto.h"
#include "ed25519.h"
static uint32_t state=0x96a4b821u;
static uint8_t next_byte(void) {
    state^=state<<13; state^=state>>17; state^=state<<5;
    return (uint8_t)state;
}
int main(void) {
    uint8_t seed[32],pub[32],priv[64],sig[64],message[256];
    for (unsigned n=0;n<128;++n) {
        unsigned len=1+(n*37u)%sizeof(message);
        for (unsigned i=0;i<sizeof(seed);++i) seed[i]=next_byte();
        for (unsigned i=0;i<len;++i) message[i]=next_byte();
        ed25519_create_keypair(pub,priv,seed);
        ed25519_sign(sig,message,len,pub,priv);
        assert(zeroos_ed25519_verify(sig,message,len,pub)==ZCRYPTO_OK);
        sig[n%sizeof(sig)]^=1;
        assert(zeroos_ed25519_verify(sig,message,len,pub)!=ZCRYPTO_OK);
        for (unsigned i=0;i<sizeof(pub);++i) pub[i]=next_byte();
        (void)zeroos_ed25519_public_key_valid(pub);
    }
    puts("Ed25519 arithmetic randomized sanitizer test: PASS");
    return 0;
}
