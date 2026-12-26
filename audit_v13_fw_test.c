/* V13 stage-6 firewall dynamic harness: drives kernel/firewall.c API on host.
 * Focus: net_fw_check_{tcp,icmp,ipv6} paths (stage6 greps these markers but
 * no repo test exercised them), direction semantics, table bounds, ids. */
#include <stdio.h>
#include <string.h>
#include <assert.h>
#include "firewall.h"
#include "net_transport.h"

static int fails=0;
#define CHECK(c,msg) do{ if(!(c)){ printf("FAIL %s (line %d)\n",msg,__LINE__); fails++; } }while(0)

int main(void){
    struct zd_fw fw;
    net_fw_init(&fw);

    /*1: default deny */
    struct zd_fw_flow f={.dir=ZD_FW_IN,.proto=ZD_FW_TCP,.dst_port=80};
    CHECK(net_fw_decide(&fw,&f)==ZD_FW_DENY,"default deny");

    /*2: invalid templates -> -22 */
    struct zd_fw_rule r; memset(&r,0,sizeof r);
    r.dir=ZD_FW_IN; r.proto=ZD_FW_TCP; r.action=ZD_FW_ALLOW; r.port_lo=80; r.port_hi=80;
    CHECK(net_fw_add(&fw,&r,0)==0,"valid add");
    struct zd_fw_rule bad=r; bad.dir=9;   CHECK(net_fw_add(&fw,&bad,0)==-22,"bad dir");
    bad=r; bad.proto=77;                  CHECK(net_fw_add(&fw,&bad,0)==-22,"bad proto");
    bad=r; bad.action=5;                  CHECK(net_fw_add(&fw,&bad,0)==-22,"bad action");
    bad=r; bad.port_lo=90; bad.port_hi=80;CHECK(net_fw_add(&fw,&bad,0)==-22,"port range inverted");
    bad=r; bad.ip_lo=100; bad.ip_hi=10;   CHECK(net_fw_add(&fw,&bad,0)==-22,"ip range inverted");
    bad=r; memset(bad.app,'A',ZD_FW_APP); /* no NUL within ZD_FW_APP */ CHECK(net_fw_add(&fw,&bad,0)==-22,"app unterminated");
    bad=r; bad.app[0]=0x05;               CHECK(net_fw_add(&fw,&bad,0)==-22,"app control char");
    CHECK(net_fw_add(&fw,NULL,0)==-22,"null template");

    /*3: decide matches dir+proto+port */
    f.dst_port=80; CHECK(net_fw_decide(&fw,&f)==ZD_FW_ALLOW,"IN:80 allow");
    f.dst_port=81; CHECK(net_fw_decide(&fw,&f)==ZD_FW_DENY,"IN:81 default deny");
    f.dir=ZD_FW_OUT; f.dst_port=80; CHECK(net_fw_decide(&fw,&f)==ZD_FW_DENY,"OUT:80 not matched by IN rule");
    f.dir=ZD_FW_IN;

    /*4: front insertion priority */
    struct zd_fw_rule deny={.dir=ZD_FW_IN,.proto=ZD_FW_ANY,.action=ZD_FW_DENY};
    CHECK(net_fw_add(&fw,&deny,1)==0,"front deny add");
    f.dst_port=80; CHECK(net_fw_decide(&fw,&f)==ZD_FW_DENY,"front rule wins (first-match)");
    CHECK(net_fw_remove(&fw,fw.rules[0].id)==0,"remove front");
    f.dst_port=80; CHECK(net_fw_decide(&fw,&f)==ZD_FW_ALLOW,"allow restored after remove");
    CHECK(net_fw_remove(&fw,0xdeadbeefU)==-2,"remove missing id -> -2");
    CHECK(net_fw_remove(NULL,1)==-22,"remove null -> -22");

    /*5: table full -> -28 */
    struct zd_fw fw2; net_fw_init(&fw2);
    struct zd_fw_rule rr={.dir=ZD_FW_OUT,.proto=ZD_FW_UDP,.action=ZD_FW_DENY};
    int added=0;
    for(int i=0;i<40;i++){ int rc=net_fw_add(&fw2,&rr,0); if(rc==0)added++; else { CHECK(rc==-28,"overflow -> -28"); break; } }
    CHECK(added==ZD_FW_MAX_RULES,"filled exactly MAX");

    /*6: check_tcp (dir forced OUT) */
    struct net_tcp_conn c={.state=TCP_ESTABLISHED};
    struct zd_fw fw3; net_fw_init(&fw3);
    struct zd_fw_rule out_allow={.dir=ZD_FW_OUT,.proto=ZD_FW_TCP,.action=ZD_FW_ALLOW,.port_lo=443,.port_hi=443};
    CHECK(net_fw_add(&fw3,&out_allow,0)==0,"add out:443");
    CHECK(net_fw_check_tcp(&fw3,&c,1,2,1234,443)==ZD_FW_ALLOW,"tcp out:443 allow");
    CHECK(net_fw_check_tcp(&fw3,&c,1,2,1234,80)==ZD_FW_DENY,"tcp out:80 deny");
    CHECK(net_fw_check_tcp(NULL,&c,1,2,1,1)==-22,"tcp null fw");
    CHECK(net_fw_check_tcp(&fw3,NULL,1,2,1,1)==-22,"tcp null conn");

    /*7: check_icmp: type/code ignored (documented limitation check) */
    CHECK(net_fw_check_icmp(&fw3,1,2,8,0)==ZD_FW_DENY,"icmp default deny");
    struct zd_fw_rule icmp_ok={.dir=ZD_FW_IN,.proto=ZD_FW_ICMP,.action=ZD_FW_ALLOW};
    CHECK(net_fw_add(&fw3,&icmp_ok,0)==0,"add icmp allow");
    CHECK(net_fw_check_icmp(&fw3,1,2,8,0)==ZD_FW_ALLOW,"icmp echo request allow");
    CHECK(net_fw_check_icmp(&fw3,1,2,3,0)==ZD_FW_ALLOW,"icmp dest-unreach ALSO allow (type ignored)");

    /*8: check_ipv6 — D-51 candidate: rule dir=OUT vs packet dir=IN */
    struct zd_fw fw4; net_fw_init(&fw4);
    struct zd_fw_rule out_only={.dir=ZD_FW_OUT,.proto=ZD_FW_TCP,.action=ZD_FW_ALLOW,.port_lo=443,.port_hi=443};
    CHECK(net_fw_add(&fw4,&out_only,0)==0,"add OUT:443 allow");
    uint8_t s[16]={0},d[16]={0};
    int v6_in_443=net_fw_check_ipv6(&fw4,s,d,6,50000,443);
    printf("%s D-51 ipv6 dir bypass: IN packet matched OUT-only rule -> %s\n", v6_in_443==ZD_FW_ALLOW?"FINDING":"ok", v6_in_443==ZD_FW_ALLOW?"ALLOW (BUG)":"DENY");
    if(v6_in_443==ZD_FW_ALLOW) fails++; /* record as failure */
    /* converse: IN-only rule vs check_tcp (OUT dir) must NOT allow */
    struct zd_fw fw5; net_fw_init(&fw5);
    struct zd_fw_rule in_only={.dir=ZD_FW_IN,.proto=ZD_FW_TCP,.action=ZD_FW_ALLOW,.port_lo=443,.port_hi=443};
    CHECK(net_fw_add(&fw5,&in_only,0)==0,"add IN:443 allow");
    CHECK(net_fw_check_tcp(&fw5,&c,1,2,1,443)==ZD_FW_DENY,"tcp OUT not allowed by IN rule (dir enforced in tcp path)");

    /*9: ipv6 fails closed: unsupported nexthdr + ip-scoped rule */
    struct zd_fw fw6; net_fw_init(&fw6);
    struct zd_fw_rule scoped={.dir=ZD_FW_IN,.proto=ZD_FW_TCP,.action=ZD_FW_ALLOW,.ip_lo=1,.ip_hi=2};
    CHECK(net_fw_add(&fw6,&scoped,0)==0,"add ip-scoped allow");
    CHECK(net_fw_check_ipv6(&fw6,s,d,6,1,1)==ZD_FW_DENY,"ipv6 + ip-scoped rule -> DENY (no truncation)");
    CHECK(net_fw_check_ipv6(&fw6,s,d,58,1,1)==ZD_FW_DENY,"ipv6 nexthdr=58 -> DENY");
    CHECK(net_fw_check_ipv6(NULL,s,d,6,1,1)==-22,"ipv6 null");
    struct zd_fw_rule deny4={.dir=ZD_FW_IN,.proto=ZD_FW_TCP,.action=ZD_FW_DENY};
    struct zd_fw fw7; net_fw_init(&fw7); net_fw_add(&fw7,&deny4,0);
    CHECK(net_fw_check_ipv6(&fw7,s,d,6,1,1)==ZD_FW_DENY,"ipv6 deny rule matches");

    /*10: established_only semantics */
    struct zd_fw fw8; net_fw_init(&fw8);
    struct zd_fw_rule est={.dir=ZD_FW_OUT,.proto=ZD_FW_TCP,.action=ZD_FW_ALLOW,.established_only=1};
    net_fw_add(&fw8,&est,0);
    struct net_tcp_conn syn={.state=TCP_SYN_SENT};
    CHECK(net_fw_check_tcp(&fw8,&syn,1,2,1,80)==ZD_FW_DENY,"established_only: SYN not allowed");
    CHECK(net_fw_check_tcp(&fw8,&c,1,2,1,80)==ZD_FW_ALLOW,"established_only: ESTAB allowed");

    /*11: stats */
    CHECK(fw.stats.flows>0,"flows counted");
    CHECK(fw.stats.rules_added>0 && fw.stats.rules_removed>0,"add/remove stats");

    /*12: null/invalid decide */
    CHECK(net_fw_decide(NULL,&f)==-22,"decide null fw");
    CHECK(net_fw_decide(&fw,NULL)==-22,"decide null flow");
    struct zd_fw_flow badf={.dir=42};
    CHECK(net_fw_decide(&fw,&badf)==-22,"decide bad dir");

    printf("audit_v13_fw_test: %s (fails=%d)\n", fails?"FAIL":"PASS", fails);
    return fails?1:0;
}
