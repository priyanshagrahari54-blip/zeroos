#include <assert.h>
#include <string.h>
#include "../kernel/net_stack.h"
#include "../kernel/net_l2.h"
#include "../kernel/net_socket.h"

static uint64_t lock_noop(void *context) { (void)context; return 0; }
static void unlock_noop(void *context, uint64_t state) {
    (void)context; (void)state;
}
static int tx_noop(void *context, const uint8_t *frame, uint16_t length) {
    (void)context; (void)frame; (void)length; return 0;
}

struct delivery { uint32_t count, interface_index; uint8_t family; uint16_t source_port, destination_port, length; uint8_t source[16], destination[16], payload[16]; };
static int delivered(void *context, uint8_t family, uint32_t index,
                     const uint8_t source[16], const uint8_t destination[16],
                     uint16_t source_port, uint16_t destination_port,
                     const uint8_t *payload, uint16_t length) {
    struct delivery *d = (struct delivery *)context;
    assert(length <= sizeof(d->payload));
    d->count++;
    d->family=family; d->interface_index=index;
    d->source_port=source_port; d->destination_port=destination_port;
    d->length=length;
    for (uint32_t i=0;i<16;i++) { d->source[i]=source[i]; d->destination[i]=destination[i]; }
    for (uint32_t i=0;i<length;i++) d->payload[i]=payload[i];
    return 0;
}

static uint32_t sum_bytes(uint32_t sum, const uint8_t *p, uint32_t n) {
    uint32_t i=0;
    while (i+1<n) { sum += ((uint32_t)p[i]<<8)|p[i+1]; i+=2; }
    if (i<n) sum += (uint32_t)p[i]<<8;
    while (sum>>16) sum=(sum&0xffffU)+(sum>>16);
    return sum;
}
static uint16_t checksum(uint32_t sum) {
    while (sum>>16) sum=(sum&0xffffU)+(sum>>16);
    return (uint16_t)~sum;
}
static void make_ipv4_udp(uint8_t *frame, uint16_t fragment, int bad_udp_checksum) {
    static const uint8_t mac[6]={0x02,0,0,0,0,1};
    for (uint32_t i=0;i<6;i++) { frame[i]=mac[i]; frame[6+i]=0x10+i; }
    frame[12]=0x08; frame[13]=0x00;
    uint8_t *ip=frame+14;
    for (uint32_t i=0;i<31;i++) ip[i]=0;
    ip[0]=0x45; ip[2]=0; ip[3]=31; ip[6]=(uint8_t)(fragment>>8); ip[7]=(uint8_t)fragment;
    ip[8]=64; ip[9]=17;
    ip[12]=192; ip[13]=0; ip[14]=2; ip[15]=1;
    ip[16]=192; ip[17]=0; ip[18]=2; ip[19]=2;
    uint16_t c=checksum(sum_bytes(0,ip,20)); ip[10]=(uint8_t)(c>>8); ip[11]=(uint8_t)c;
    uint8_t *udp=ip+20;
    udp[0]=0x04; udp[1]=0xd2; udp[2]=0x27; udp[3]=0x0f;
    udp[4]=0; udp[5]=11; udp[6]=udp[7]=0;
    udp[8]='n'; udp[9]='e'; udp[10]='t';
    uint32_t sum=0;
    sum=sum_bytes(sum,ip+12,8);
    uint8_t pseudo[4]={0,17,0,11}; sum=sum_bytes(sum,pseudo,4);
    sum=sum_bytes(sum,udp,11);
    uint16_t uc=checksum(sum); if (!uc) uc=0xffff;
    if (bad_udp_checksum) uc^=1;
    udp[6]=(uint8_t)(uc>>8); udp[7]=(uint8_t)uc;
}

static uint32_t make_ipv4_protocol(uint8_t *frame, uint8_t protocol) {
    static const uint8_t local_mac[6]={0x02,0,0,0,0,1};
    const uint32_t transport_length = protocol == 6U ? 20U : 8U;
    const uint32_t frame_length = 14U + 20U + transport_length;
    memset(frame,0,frame_length);
    memcpy(frame,local_mac,sizeof(local_mac));
    for (uint32_t i=0;i<6;i++) frame[6+i]=(uint8_t)(0x10U+i);
    frame[12]=0x08; frame[13]=0x00;
    uint8_t *ip=frame+14;
    ip[0]=0x45; ip[2]=(uint8_t)((20U+transport_length)>>8);
    ip[3]=(uint8_t)(20U+transport_length); ip[8]=64; ip[9]=protocol;
    ip[12]=192; ip[13]=0; ip[14]=2; ip[15]=1;
    ip[16]=192; ip[17]=0; ip[18]=2; ip[19]=2;
    uint8_t *transport=ip+20;
    if (protocol == 6U) {
        transport[0]=0x04; transport[1]=0xd2;
        transport[2]=0x01; transport[3]=0xbb;
        transport[12]=0x50; transport[13]=0x02;
    } else {
        /* Section N: a well-formed ICMPv4 echo request, checksum included,
         * so the firewall-allow path reaches the "unsupported transport"
         * outcome rather than being rejected as malformed. */
        transport[0]=8; transport[1]=0;
        transport[4]=0x12; transport[5]=0x34; transport[6]=0; transport[7]=1;
        uint16_t icmp_checksum=checksum(sum_bytes(0,transport,transport_length));
        transport[2]=(uint8_t)(icmp_checksum>>8);
        transport[3]=(uint8_t)icmp_checksum;
    }
    uint16_t c=checksum(sum_bytes(0,ip,20));
    ip[10]=(uint8_t)(c>>8); ip[11]=(uint8_t)c;
    return frame_length;
}

int main(void) {
    struct netif interface;
    struct net_stack stack;
    struct delivery delivery={0};
    uint8_t mac[6]={0x02,0,0,0,0,1};
    uint8_t frame[45];
    struct zd_fw_rule rule={0};
    struct zd_fw invalid_app_policy;
    struct zd_fw_rule unterminated_app={0};
    net_fw_init(&invalid_app_policy);
    unterminated_app.dir=ZD_FW_IN;
    unterminated_app.proto=ZD_FW_ANY;
    unterminated_app.action=ZD_FW_ALLOW;
    memset(unterminated_app.app,'x',sizeof(unterminated_app.app));
    assert(net_fw_add(&invalid_app_policy,&unterminated_app,0)==-22);
    assert(netif_init(&interface,"test0",7,mac,1500,0,tx_noop,lock_noop,unlock_noop)==0);
    assert(netif_set_link(&interface,1)==0);
    net_stack_init(&stack,delivered,&delivery);
    assert(net_stack_set_ipv4_address(&stack,0)==-1);
    assert(net_stack_set_ipv4_address(&stack,0xe0000001U)==-1);

    make_ipv4_udp(frame,0,0);
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==1);
    assert(stack.stats.policy_drops==1 && delivery.count==0); /* no address */
    assert(net_stack_set_ipv4_address(&stack,0xc0000202U)==0);
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==1);
    assert(stack.stats.policy_drops==2 && delivery.count==0); /* firewall default deny */

    rule.dir=ZD_FW_IN; rule.proto=ZD_FW_UDP; rule.action=ZD_FW_ALLOW;
    rule.port_lo=9999; rule.port_hi=9999;
    assert(net_fw_add(&stack.ipv4_firewall,&rule,0)==0);
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==0);
    assert(delivery.count==1 && delivery.family==NET_STACK_FAMILY_IPV4);
    assert(delivery.interface_index==7 && delivery.source_port==1234 &&
           delivery.destination_port==9999 && delivery.length==3);
    assert(delivery.payload[0]=='n' && delivery.payload[2]=='t');
    assert(delivery.source[10]==0xff && delivery.source[11]==0xff &&
           delivery.source[12]==192 && delivery.source[15]==1);

    make_ipv4_udp(frame,0,1);
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==-1);
    assert(stack.stats.udp_checksum_errors==1 && delivery.count==1);
    make_ipv4_udp(frame,0x2000,0);
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==1);
    assert(stack.stats.fragments==1 && delivery.count==1);

    make_ipv4_udp(frame,0,0);
    frame[14+10]^=1; /* Invalid IPv4 header checksum. */
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==-1);
    assert(stack.stats.malformed==1);
    assert(net_stack_input(&stack,&interface,frame,13)==-1);
    make_ipv4_udp(frame,0,0);
    frame[6]=0x01; /* Source MACs must be unicast. */
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==-1);
    uint8_t oversized[1600];
    for (uint32_t i=0;i<sizeof(oversized);i++) oversized[i]=0;
    assert(net_stack_input(&stack,&interface,oversized,sizeof(oversized))==-1);
    assert(stack.stats.malformed==4);

    make_ipv4_udp(frame,0,0);
    frame[14+16+3]=99; /* Validly re-checksummed unicast for another host. */
    frame[14+10]=frame[14+11]=0;
    uint16_t ip_checksum=checksum(sum_bytes(0,frame+14,20));
    frame[14+10]=(uint8_t)(ip_checksum>>8); frame[14+11]=(uint8_t)ip_checksum;
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==1);
    make_ipv4_udp(frame,0,0);
    frame[0]=0x04; /* Not our unicast MAC. */
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==1);
    assert(stack.stats.policy_drops==4);

    /* Unsupported traffic must fail closed instead of silently passing through
     * the generic "unsupported" path. */
    make_ipv4_udp(frame,0,0);
    frame[12]=0x88; frame[13]=0x88; /* unsupported ethertype */
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==1);
    assert(stack.stats.policy_drops==5);

    /* A bounded poll drains only the caller's budget, leaving work queued. */
    make_ipv4_udp(frame,0,0);
    assert(netif_receive(&interface,frame,sizeof(frame))==0);
    assert(netif_receive(&interface,frame,sizeof(frame))==0);
    assert(net_stack_poll(&stack,&interface,1)==1);
    assert(delivery.count==2);
    assert(net_stack_poll(&stack,&interface,1)==1);
    assert(delivery.count==3);
    assert(net_stack_poll(&stack,&interface,4)==0);
    assert(stack.stats.udp_delivered==3);

    /* End-to-end receive path: validated IPv4/UDP is demultiplexed into an
     * owner-bound, generation-tagged bounded UDP endpoint. */
    struct net_udp_socket_table sockets;
    struct net_udp_receive_info socket_info;
    uint64_t socket_handle;
    uint8_t socket_payload[16];
    net_udp_socket_table_init(&sockets);
    assert(net_udp_socket_bind(&sockets,42,0xc0000202U,9999,
                               &socket_handle)==0);
    net_stack_init(&stack,net_udp_socket_dispatch,&sockets);
    assert(net_stack_set_ipv4_address(&stack,0xc0000202U)==0);
    assert(net_fw_add(&stack.ipv4_firewall,&rule,0)==0);
    make_ipv4_udp(frame,0,0);
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==0);
    assert(net_udp_socket_receive(&sockets,42,socket_handle,socket_payload,
                                  sizeof(socket_payload),&socket_info)==0);
    assert(socket_info.source_address==0xc0000201U &&
           socket_info.source_port==1234 && socket_info.length==3);
    assert(socket_payload[0]=='n' && socket_payload[2]=='t');
    assert(net_udp_socket_receive(&sockets,7,socket_handle,socket_payload,
                                  sizeof(socket_payload),&socket_info)==-1);

    /* TCP and ICMP ingress must pass the firewall before being rejected as
     * unsupported transports; an allow rule does not imply protocol support. */
    struct zd_fw_rule tcp_rule = {
        .dir=ZD_FW_IN, .proto=ZD_FW_TCP, .action=ZD_FW_DENY,
        .port_lo=443, .port_hi=443
    };
    assert(net_fw_add(&stack.ipv4_firewall,&tcp_rule,1)==0);
    uint8_t policy_frame[64];
    uint32_t policy_length=make_ipv4_protocol(policy_frame,6);
    uint64_t denied_before=stack.ipv4_firewall.stats.denied;
    assert(net_stack_input(&stack,&interface,policy_frame,policy_length)==1);
    assert(stack.ipv4_firewall.stats.denied==denied_before+1);
    assert(net_fw_remove(&stack.ipv4_firewall,
                         stack.ipv4_firewall.rules[0].id)==0);
    tcp_rule.action=ZD_FW_ALLOW;
    assert(net_fw_add(&stack.ipv4_firewall,&tcp_rule,0)==0);
    uint64_t allowed_before=stack.ipv4_firewall.stats.allowed;
    assert(net_stack_input(&stack,&interface,policy_frame,policy_length)==1);
    assert(stack.ipv4_firewall.stats.allowed==allowed_before+1);
    assert(stack.stats.unsupported==1);
    policy_frame[14U+20U+12U]=0x40; /* TCP data offset below minimum. */
    policy_frame[14U+10U]=policy_frame[14U+11U]=0;
    uint16_t policy_ip_checksum=checksum(sum_bytes(0,policy_frame+14U,20U));
    policy_frame[14U+10U]=(uint8_t)(policy_ip_checksum>>8);
    policy_frame[14U+11U]=(uint8_t)policy_ip_checksum;
    assert(net_stack_input(&stack,&interface,policy_frame,policy_length)==-1);

    struct zd_fw_rule icmp_rule = {
        .dir=ZD_FW_IN, .proto=ZD_FW_ICMP, .action=ZD_FW_ALLOW
    };
    assert(net_fw_add(&stack.ipv4_firewall,&icmp_rule,0)==0);
    policy_length=make_ipv4_protocol(policy_frame,1);
    allowed_before=stack.ipv4_firewall.stats.allowed;
    assert(net_stack_input(&stack,&interface,policy_frame,policy_length)==1);
    assert(stack.ipv4_firewall.stats.allowed==allowed_before+1);
    assert(stack.stats.unsupported==2);
    assert(stack.stats.icmp_validated==1);
    /* A corrupt ICMPv4 checksum is malformed, not a valid probe. */
    policy_frame[14U+20U+7U]^=0x01;
    assert(net_stack_input(&stack,&interface,policy_frame,policy_length)==-1);
    assert(stack.stats.icmp_validated==1);
    policy_frame[14U+20U+7U]^=0x01;

    /* IPv6 packets must pass the firewall before unsupported transport
     * handling. IPv4-scoped rules must never accidentally authorize IPv6. */
    net_stack_init(&stack,net_udp_socket_dispatch,&sockets);
    uint8_t ipv6_frame[14U + 40U + 8U];
    memset(ipv6_frame,0,sizeof(ipv6_frame));
    ipv6_frame[0]=0x02; ipv6_frame[5]=0x01;
    ipv6_frame[6]=0x10; ipv6_frame[11]=0x15;
    ipv6_frame[12]=0x86; ipv6_frame[13]=0xdd;
    ipv6_frame[14]=0x60;
    ipv6_frame[18]=0; ipv6_frame[19]=8;
    ipv6_frame[20]=17; ipv6_frame[21]=64;
    ipv6_frame[22]=0x20; ipv6_frame[23]=0x01;
    ipv6_frame[24]=0x0d; ipv6_frame[25]=0xb8; ipv6_frame[37]=1;
    ipv6_frame[38]=0x20; ipv6_frame[39]=0x01;
    ipv6_frame[40]=0x0d; ipv6_frame[41]=0xb8; ipv6_frame[53]=2;
    ipv6_frame[54]=0x04; ipv6_frame[55]=0xd2;
    ipv6_frame[56]=0x27; ipv6_frame[57]=0x0f;
    ipv6_frame[58]=0; ipv6_frame[59]=8;
    uint64_t ipv6_denied_before=stack.ipv4_firewall.stats.denied;
    assert(net_stack_input(&stack,&interface,ipv6_frame,sizeof(ipv6_frame))==1);
    assert(stack.ipv4_firewall.stats.denied==ipv6_denied_before+1);
    struct zd_fw_rule ipv6_allow = {
        .dir=ZD_FW_IN, .proto=ZD_FW_UDP, .action=ZD_FW_ALLOW,
        .port_lo=9999, .port_hi=9999
    };
    assert(net_fw_add(&stack.ipv4_firewall,&ipv6_allow,0)==0);
    uint64_t ipv6_allowed_before=stack.ipv4_firewall.stats.allowed;
    assert(net_stack_input(&stack,&interface,ipv6_frame,sizeof(ipv6_frame))==1);
    assert(stack.ipv4_firewall.stats.allowed==ipv6_allowed_before+1);
    assert(stack.stats.unsupported==1);

    /* Audit D-51 regression: the IPv6 checker evaluates inbound packets, so
     * an OUT-only ALLOW rule must never authorize one (previously
     * flow.dir was overwritten with rule->dir inside the loop, making the
     * direction guard in fw_match_common vacuous), while an IN rule must. */
    {
        struct zd_fw dir_fw;
        uint8_t src6[16]={0x20,0x01,0x0d,0xb8};
        uint8_t dst6[16]={0x20,0x01,0x0d,0xb8,0,0,0,0,0,0,0,0,0,0,0,2};
        struct zd_fw_rule out_tcp={.dir=ZD_FW_OUT,.proto=ZD_FW_TCP,.action=ZD_FW_ALLOW,.port_lo=443,.port_hi=443};
        struct zd_fw_rule in_udp={.dir=ZD_FW_IN,.proto=ZD_FW_UDP,.action=ZD_FW_ALLOW,.port_lo=9999,.port_hi=9999};
        struct zd_fw_rule out_udp={.dir=ZD_FW_OUT,.proto=ZD_FW_UDP,.action=ZD_FW_ALLOW,.port_lo=9999,.port_hi=9999};

        net_fw_init(&dir_fw);
        assert(net_fw_add(&dir_fw,&out_tcp,0)==0);
        assert(net_fw_check_ipv6(&dir_fw,src6,dst6,6,49152,443)==ZD_FW_DENY);
        assert(net_fw_add(&dir_fw,&in_udp,0)==0);
        assert(net_fw_check_ipv6(&dir_fw,src6,dst6,17,49152,9999)==ZD_FW_ALLOW);
        assert(net_fw_check_ipv6(&dir_fw,src6,dst6,6,49152,443)==ZD_FW_DENY);

        net_fw_init(&dir_fw);
        assert(net_fw_add(&dir_fw,&out_udp,0)==0);
        assert(net_fw_check_ipv6(&dir_fw,src6,dst6,17,49152,9999)==ZD_FW_DENY);
    }

    /* The kernel sandbox's interface-scoped network gate sits before UDP
     * delivery, and an allow must name the actual ingress interface. */
    net_stack_init(&stack,net_udp_socket_dispatch,&sockets);
    assert(net_stack_set_ipv4_address(&stack,0xc0000202U)==0);
    assert(net_fw_add(&stack.ipv4_firewall,&rule,0)==0);
    sandbox_enforce_all(&stack.sandbox);
    make_ipv4_udp(frame,0,0);
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==1);
    assert(stack.stats.policy_drops==1);
    struct zd_sandbox_rule allow_ingress = {
        .action=ZD_SANDBOX_ALLOW, .resource=ZD_SANDBOX_RES_NETWORK
    };
    memcpy(allow_ingress.target,"test0",6);
    assert(sandbox_add_rule(&stack.sandbox,&allow_ingress)==0);
    assert(net_stack_input(&stack,&interface,frame,sizeof(frame))==0);
    assert(net_udp_socket_receive(&sockets,42,socket_handle,socket_payload,
                                  sizeof(socket_payload),&socket_info)==0);
    return 0;
}
