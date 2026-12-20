/* V14 hunt: net_tcp_input returns -2 (ESTABLISHED seq mismatch) — undocumented in net_transport.h (D-54 INFO).
 * crypto authentication edges + TCP/UDP transport invariants.
 * Crypto: any accepted tamper = auth bypass (critical).
 * Transport: state machine must stay within enum + ordering invariants. */
#include <stdio.h>
#include <string.h>
#include <stdint.h>
#include <stdlib.h>
#include "crypto.h"
#include "net_transport.h"

static uint64_t rng=0x9e3779b97f4a7c15ULL;
static uint32_t rnd(void){ rng^=rng<<13; rng^=rng>>7; rng^=rng<<17; return (uint32_t)(rng>>32); }

static long fails=0, checks=0;
static const char *fm[128]; static long fv[128]; static int fn=0;
static void bfail(const char *m){ for(int i=0;i<fn;i++) if(fm[i]==m){fv[i]++;return;} if(fn<128){fm[fn]=m;fv[fn]=1;fn++;} }
#define CHECK(c,msg) do{ checks++; if(!(c)){ fails++; bfail(msg); } }while(0)
static void dump_fails(void){ for(int i=0;i<fn;i++) printf("  FAIL-TYPE %s : %ld\n", fm[i], fv[i]); }

static void aead_tamper_tests(void){
    uint8_t key[32], nonce[12], pt[64], ct[128], tag[16], out[128], aad[32];
    for(int iter=0; iter<200; iter++){
        uint32_t mlen=rnd()%64, aadlen=rnd()%32;
        for(int i=0;i<32;i++) key[i]=(uint8_t)rnd();
        for(int i=0;i<12;i++) nonce[i]=(uint8_t)rnd();
        for(uint32_t i=0;i<mlen;i++) pt[i]=(uint8_t)rnd();
        for(uint32_t i=0;i<aadlen;i++) aad[i]=(uint8_t)rnd();
        int rc=zeroos_aead_encrypt(key,nonce,aad,aadlen,pt,mlen,ct,tag);
        CHECK(rc==0,"encrypt");
        /* roundtrip */
        memset(out,0xAA,sizeof out);
        rc=zeroos_aead_decrypt(key,nonce,aad,aadlen,ct,mlen,tag,out);
        CHECK(rc==0 && memcmp(out,pt,mlen)==0,"roundtrip");
        /* every single-byte tamper in ct must be rejected */
        if(mlen>0){
            uint32_t pos=rnd()%mlen; uint8_t save=ct[pos];
            ct[pos]^=(uint8_t)(1u<<(rnd()%8));
            rc=zeroos_aead_decrypt(key,nonce,aad,aadlen,ct,mlen,tag,out);
            CHECK(rc!=0,"ct tamper accepted");
            ct[pos]=save;
        }
        /* tag tamper must be rejected */
        uint8_t st=tag[rnd()%16];
        tag[rnd()%16]^=0x80; /* note: may hit different byte; flip guaranteed bit */
        tag[0]=st^0x01;
        rc=zeroos_aead_decrypt(key,nonce,aad,aadlen,ct,mlen,tag,out);
        CHECK(rc!=0,"tag tamper accepted");
        /* wrong key must fail */
        uint8_t k2[32]; memcpy(k2,key,32); k2[rnd()%32]^=0x40;
        rc=zeroos_aead_decrypt(k2,nonce,aad,aadlen,ct,mlen,tag,out);
        CHECK(rc!=0,"wrong key accepted");
        /* aad tamper must fail */
        if(aadlen){ uint8_t a0=aad[0]; aad[0]^=1;
            rc=zeroos_aead_decrypt(key,nonce,aad,aadlen,ct,mlen,tag,out);
            CHECK(rc!=0,"aad tamper accepted"); aad[0]=a0; }
        /* fresh sanity: re-encrypt then decrypt must succeed */
        rc=zeroos_aead_encrypt(key,nonce,aad,aadlen,pt,mlen,ct,tag);
        CHECK(rc==0,"sanity re-encrypt");
        rc=zeroos_aead_decrypt(key,nonce,aad,aadlen,ct,mlen,tag,out);
        CHECK(rc==0 && memcmp(out,pt,mlen)==0,"sanity decrypt");
    }
}

static void poly1305_chunk_tests(void){
    uint8_t key[32], msg[200], tag1[16], tag2[16];
    for(int iter=0; iter<300; iter++){
        uint32_t mlen=rnd()%200;
        for(int i=0;i<32;i++) key[i]=(uint8_t)rnd();
        for(uint32_t i=0;i<mlen;i++) msg[i]=(uint8_t)rnd();
        zeroos_poly1305(key,msg,mlen,tag1);
        /* chunked */
        struct zeroos_poly1305_ctx ctx;
        zeroos_poly1305_init(&ctx,key);
        uint32_t off=0;
        while(off<mlen){
            uint32_t chunk=1+rnd()%37;
            if(off+chunk>mlen) chunk=mlen-off;
            zeroos_poly1305_update(&ctx,msg+off,chunk);
            off+=chunk;
        }
        zeroos_poly1305_final(&ctx,tag2);
        CHECK(memcmp(tag1,tag2,16)==0,"poly1305 chunked != one-shot");
        /* tamper msg -> tag must differ (mac covers msg) */
        if(mlen){
            msg[rnd()%mlen]^=1;
            zeroos_poly1305(key,msg,mlen,tag2);
            CHECK(memcmp(tag1,tag2,16)!=0,"poly1305 msg tamper no effect");
        }
    }
}

static void chacha_identity_tests(void){
    uint8_t key[32], nonce[12], buf[128], copy[128];
    for(int iter=0; iter<100; iter++){
        uint32_t len=1+rnd()%128;
        for(int i=0;i<32;i++) key[i]=(uint8_t)rnd();
        for(int i=0;i<12;i++) nonce[i]=(uint8_t)rnd();
        for(uint32_t i=0;i<len;i++) buf[i]=(uint8_t)rnd();
        memcpy(copy,buf,len);
        zeroos_chacha20_xor(key,0,nonce,buf,buf,len);
        CHECK(memcmp(buf,copy,len)!=0||len==0,"xor no-op?");
        zeroos_chacha20_xor(key,0,nonce,buf,buf,len);
        CHECK(memcmp(buf,copy,len)==0,"double-xor identity fails");
        /* known counter semantics: two different counters differ */
        uint8_t a[64],b[64];
        zeroos_chacha20_block(key,0,nonce,a);
        zeroos_chacha20_block(key,1,nonce,b);
        CHECK(memcmp(a,b,64)!=0,"counter0==counter1");
    }
}

static void tcp_invariant_tests(void){
    const uint8_t flagsets[]={0x00,0x02,0x10,0x12,0x01,0x11,0x04,0x05,0x19,0x1A,0x08,0x0C};
    for(int iter=0; iter<200000; iter++){
        struct net_tcp_conn c;
        c.state=(enum net_tcp_state)(rnd()%11);
        c.snd_una=rnd()%1000; c.snd_nxt=c.snd_una+rnd()%100;
        c.rcv_nxt=rnd()%1000; c.retries=rnd()%10; c.deadline=rnd()%1000;
        uint8_t flags=flagsets[rnd()%12];
        uint32_t seq=rnd()%1200, ack=rnd()%1200, now=rnd()%1000, timeout=1+rnd()%50;
        uint32_t old_una=c.snd_una;
        int rc=net_tcp_input(&c,flags,seq,ack,now,timeout);
        /* invariants: state stays a valid enum, ack never rewinds snd_una */
        CHECK(c.state>=TCP_CLOSED && c.state<=TCP_TIME_WAIT,"tcp state out of enum");
        CHECK(c.snd_una>=old_una,"snd_una went backwards");
        CHECK(c.snd_una<=c.snd_nxt,"snd_una > snd_nxt");
        CHECK(rc>=-2 && rc<=1,"tcp_input rc out of range"); /* actual contract: -2 = seq mismatch */
        /* timeout path */
        rc=net_tcp_timeout(&c,now,1+rnd()%5,1+rnd()%30);
        CHECK(c.state>=TCP_CLOSED && c.state<=TCP_TIME_WAIT,"state invalid after timeout");
        CHECK(rc>=-1 && rc<=1,"timeout rc range");
        CHECK(c.retries<1000,"retries unbounded");
    }
}

static void udp_parse_tests(void){
    for(int iter=0; iter<100000; iter++){
        uint8_t buf[64]; uint32_t avail=rnd()%64;
        for(uint32_t i=0;i<avail;i++) buf[i]=(uint8_t)rnd();
        struct net_udp_view v;
        int rc=net_udp_parse(buf,avail,&v);
        if(rc==0){
            CHECK(avail>=8,"udp ok with avail<8");
            CHECK(v.length>=8 && v.length<=avail,"udp length out of buffer");
            CHECK((uint32_t)(v.payload-buf)+v.payload_length<=avail,"udp payload OOB");
            CHECK(v.payload_length==(uint32_t)v.length-8,"udp payload len mismatch");
        } else {
            CHECK(rc==-1,"udp rc not -1");
        }
    }
}

int main(void){
    aead_tamper_tests();
    poly1305_chunk_tests();
    chacha_identity_tests();
    tcp_invariant_tests();
    udp_parse_tests();
    dump_fails(); printf("audit_v14_fuzz: checks=%ld fails=%ld -> %s\n", checks, fails, fails?"FAIL":"ALL PASSED");
    return fails?1:0;
}
