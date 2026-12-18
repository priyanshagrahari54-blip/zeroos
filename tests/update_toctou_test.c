/* Force a caller buffer mutation at the verification boundary. The verifier
 * is real Ed25519; only the mutation timing is injected by the linker wrap. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <zeroos/desktop/update.h>
#include "crypto.h"
#include "ed25519.h"

static uint8_t *caller_payload;
static uint8_t *caller_signature;
static const uint8_t expected[] = {1,2,3,4,5};
static int staged;

int __real_zeroos_ed25519_verify(const uint8_t *,const uint8_t *,uint32_t,
                                 const uint8_t *);
int __wrap_zeroos_ed25519_verify(const uint8_t *sig,const uint8_t *message,
                                 uint32_t length,const uint8_t *key) {
    caller_payload[0]^=0xff;
    caller_signature[0]^=0xff;
    return __real_zeroos_ed25519_verify(sig,message,length,key);
}
static int stage(void *ctx,const uint8_t *payload,uint32_t len) {
    (void)ctx;
    assert(len==sizeof(expected));
    assert(memcmp(payload,expected,len)==0);
    ++staged;
    return 0;
}
int main(void) {
    struct zd_update update;
    struct zd_update_ops ops={0};
    uint8_t seed[32]={1}, public_key[32], private_key[64], signature[64];
    uint8_t payload[sizeof(expected)], message[ZD_UPDATE_SIGNED_MESSAGE_MAX];
    uint32_t length=0;
    memcpy(payload,expected,sizeof(payload));
    caller_payload=payload;
    caller_signature=signature;
    ed25519_create_keypair(public_key,private_key,seed);
    assert(zd_update_signed_message_encode("test",payload,sizeof(payload),
                                           message,sizeof(message),&length)==0);
    ed25519_sign(signature,message,length,public_key,private_key);
    ops.stage_apply=stage;
    zd_update_init(&update,&ops);
    assert(zd_update_set_trust_key(&update,public_key)==0);
    assert(zd_update_begin(&update,"test")==0);
    assert(zd_update_event(&update,ZD_UPD_EV_DOWNLOAD_OK)==0);
    assert(zd_update_verify_signed_payload(&update,"test",payload,
                                            sizeof(payload),signature)==0);
    assert(payload[0]!=expected[0]);
    assert(zd_update_event(&update,ZD_UPD_EV_VERIFY_OK)==0);
    assert(zd_update_event(&update,ZD_UPD_EV_STAGE_OK)==0);
    assert(staged==1);
    puts("update immutable payload test: PASS");
    return 0;
}
