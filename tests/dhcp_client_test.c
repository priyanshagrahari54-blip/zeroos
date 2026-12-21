#include <assert.h>
#include "../kernel/dhcp_core.h"
static void base(uint8_t*p,uint8_t type){for(unsigned i=0;i<260;i++)p[i]=0;p[0]=2;p[1]=1;p[2]=6;p[7]=1;p[16]=192;p[17]=0;p[18]=2;p[19]=44;p[236]=0x63;p[237]=0x82;p[238]=0x53;p[239]=0x63;p[240]=53;p[241]=1;p[242]=type;}
int main(void){uint8_t p[260];struct dhcp_client c={0};base(p,2);p[243]=54;p[244]=4;p[245]=192;p[246]=0;p[247]=2;p[248]=1;p[249]=255;assert(dhcp_client_start(&c,1,100)==0);assert(dhcp_client_tick(&c,100,5,3)==DHCP_ACTION_DISCOVER);assert(dhcp_client_receive(&c,p,250,101)==1&&c.state==DHCP_REQUESTING&&c.address==0xc000022cU);assert(dhcp_client_tick(&c,101,5,3)==DHCP_ACTION_REQUEST);base(p,5);p[243]=54;p[244]=4;p[245]=192;p[246]=0;p[247]=2;p[248]=1;p[249]=51;p[250]=4;p[251]=0;p[252]=0;p[253]=0;p[254]=100;p[255]=58;p[256]=4;p[257]=0;p[258]=0;p[259]=0;/* truncated options must be rejected */assert(dhcp_client_receive(&c,p,sizeof(p),110)==-1);uint8_t a[270]={0};base(a,5);a[243]=54;a[244]=4;a[245]=192;a[246]=0;a[247]=2;a[248]=1;a[249]=51;a[250]=4;a[251]=0;a[252]=0;a[253]=0;a[254]=100;a[255]=58;a[256]=4;a[257]=0;a[258]=0;a[259]=0;a[260]=50;a[261]=59;a[262]=4;a[263]=0;a[264]=0;a[265]=0;a[266]=87;a[267]=255;assert(dhcp_client_receive(&c,a,sizeof(a),110)==3&&c.state==DHCP_BOUND);assert(dhcp_client_tick(&c,159,5,3)==DHCP_ACTION_NONE);assert(dhcp_client_tick(&c,160,5,3)==DHCP_ACTION_RENEW);assert(dhcp_client_tick(&c,197,5,3)==DHCP_ACTION_REBIND);assert(dhcp_client_tick(&c,210,5,3)==DHCP_ACTION_EXPIRED&&c.state==DHCP_FAILED);
    /* D-34: discovery exhaustion is not terminal. */
    {struct dhcp_client f={0};assert(dhcp_client_start(&f,7,0)==0);
     assert(dhcp_client_tick(&f,0,5,3)==DHCP_ACTION_DISCOVER);
     assert(dhcp_client_tick(&f,5,5,3)==DHCP_ACTION_DISCOVER);
     assert(dhcp_client_tick(&f,10,5,3)==DHCP_ACTION_DISCOVER);
     assert(dhcp_client_tick(&f,15,5,3)==DHCP_ACTION_NONE&&f.state==DHCP_FAILED);
     assert(dhcp_client_tick(&f,19,5,3)==DHCP_ACTION_NONE);
     assert(dhcp_client_tick(&f,20,5,3)==DHCP_ACTION_DISCOVER&&f.state==DHCP_SELECTING);
     uint8_t q[260]={0};base(q,2);q[7]=7;q[243]=54;q[244]=4;q[245]=192;q[246]=0;q[247]=2;q[248]=1;q[249]=255;
     assert(dhcp_client_receive(&f,q,250,21)==1&&f.state==DHCP_REQUESTING);}
    /* D-34: a failed lease re-discovers after the backoff deadline. */
    assert(dhcp_client_tick(&c,214,5,3)==DHCP_ACTION_NONE);
    assert(dhcp_client_tick(&c,215,5,3)==DHCP_ACTION_DISCOVER&&c.state==DHCP_SELECTING);
    return 0;}
