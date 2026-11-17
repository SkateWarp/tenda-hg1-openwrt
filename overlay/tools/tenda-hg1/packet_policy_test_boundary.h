/* SPDX-License-Identifier: GPL-2.0-only */
/* Production runtime and skb writer, with allocation/lock services modeled
 * by the NIC component tests. Hardware owners are explicit test inputs. */
#include <errno.h>
#include "gpon_omci_runtime.h"
static struct omci_policy_runtime packet_runtime;
static struct omci_service_policy packet_candidate;
static unsigned packet_fault, packet_writes;
#define GFP_ATOMIC 0
static int skb_tailroom(struct sk_buff *s) { return (int)s->capacity-(int)s->len; }
static int skb_cow(struct sk_buff *s, unsigned n)
{
    CHECK(!n); packet_writes++;
    if(packet_fault==4) omci_runtime_withdraw(&packet_runtime);
    return packet_fault==3 ? -ENOMEM : 0;
}
static int pskb_expand_head(struct sk_buff *s, unsigned h, unsigned tail, unsigned gfp)
{
    CHECK(!h && !gfp && s->capacity+tail<=RX_BUF_SIZE);
    if(packet_fault==5) return -ENOMEM;
    s->capacity+=tail; return 0;
}
static void skb_trim(struct sk_buff *s, unsigned n) { CHECK(n<=s->len); s->len=n; }
static void skb_reset_mac_header(struct sk_buff *s) { (void)s; }
#include "hg1_packet_skb.h"
#define rtl9602c_pon_call(fn, absent, ...) fn(__VA_ARGS__)
#define rtl9602c_pon_notify(fn, ...) fn(__VA_ARGS__)
#define rtl9602c_packet_write gpon_packet_write
static bool luna_gpon_packet_prepare(const u8 *data, unsigned len, bool ds, u16 gem,
                                     struct omci_packet_decision *decision)
{
    return omci_runtime_prepare(&packet_runtime,data,len,ds,gem,decision)==OMCI_POLICY_FORWARD;
}
static bool luna_gpon_packet_validate(const struct omci_packet_decision *decision)
{
    return omci_runtime_validate(&packet_runtime,decision);
}
static bool luna_gpon_packet_wire_mode(void)
{
    return packet_runtime.wire;
}
static void packet_policy_init(u16 uni, u16 gem, u8 flow, bool insert)
{
    struct omci_runtime_owner owner={gem,1000,flow,3};
    struct omci_policy_route *r=&packet_candidate.route[0];
    struct gpon_vlan_program *p=&packet_candidate.program[0];
    struct gpon_ext_vlan_row row={.f_out_pri=15,.f_in_pri=8,.f_out_vid=4096,.f_in_vid=100,
        .t_remove=1,.t_out_pri=15,.t_in_pri=8,.t_in_vid=500,.t_in_tpid=4};
    memset(&packet_runtime,0,sizeof(packet_runtime));
    memset(&packet_candidate,0,sizeof(packet_candidate));
    packet_fault=packet_writes=0;
    packet_candidate.ready=true; packet_candidate.routes=packet_candidate.programs=1;
    r->path.uni_class=uni; r->path.uni_inst=0x101; r->path.gem_port=gem;
    r->path.flags=OMCI_SERVICE_ALLOC_KNOWN; r->path.alloc_id=1000;
    r->path.direction=3; r->mapper=OMCI_POLICY_ABSENT;
    memset(r->filter,OMCI_POLICY_ABSENT,sizeof(r->filter));
    memset(r->program,OMCI_POLICY_ABSENT,sizeof(r->program)); r->program[0]=0;
    p->input_tpid=p->output_tpid=0x8100; p->rows=1; p->downstream_mode=5;
    if(insert) {row.f_in_pri=15;row.f_in_vid=4096;row.t_remove=0;row.t_in_pri=3;}
    gpon_ext_vlan_row_encode(&row,p->row[0]);
    CHECK(gpon_vlan_program_valid(p));
    const struct omci_service_endpoints endpoint={.ethernet=0x101,.veip=0x101,
        .ethernet_present=uni==11,.veip_present=uni==329};
    CHECK(!omci_runtime_publish(&packet_runtime,&packet_candidate,&owner,1,&endpoint,false));
}
static void packet_policy_wire_init(u16 gem, u8 flow)
{
    const struct omci_service_endpoints endpoints={.veip=0x101,.veip_present=true};
    const struct omci_runtime_owner owner={gem,1000,flow,3};

    packet_policy_init(329,gem,flow,false);
    CHECK(!omci_runtime_publish(&packet_runtime,&packet_candidate,&owner,1,&endpoints,true));
}
static void packet_policy_frame(u8 *data, bool tagged, u16 vid)
{
    memset(data,0,64); for(unsigned i=0;i<12;i++)data[i]=0x10+i;
    if(tagged) {data[12]=0x81;data[13]=0;data[14]=(3u<<5)|(vid>>8);data[15]=vid;}
    unsigned off=tagged?16:12;
    data[off]=0x88;data[off+1]=0x8e;
    for(unsigned i=off+2;i<64;i++)data[i]=i*3;
}
