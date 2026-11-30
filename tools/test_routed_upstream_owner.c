/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include "gpon_common.h"
#include "gpon_omci_me.h"

#define LUNA_SVC_N 60
#define LUNA_SVC_VIDS 64
#define LUNA_SVC_FLOW_FIRST 4
#define LUNA_IDLE_TCONT_N 8
#define LUNA_IDLE_TCONT_FIRST 8
#define GPON_OMCC_PHYS_QID 0
#define GPON_DATA_FLOW 1
#define GPON_MCAST_GEM 4094
#define READ_ONCE(x) (x)
static struct { unsigned int tcont_group, tcont_queue_max, sch_qmap_bits, classify_sid_num, scratch_phys_qid; }
	chip = { 4, 16, 16, 128, 127 }, *swc = &chip;
static struct omci_onu onu;
struct lease_adapter {
	int (*quiesce)(void *, bool);
	int (*block_atomic)(void *);
};
static struct {void *cookie; const struct lease_adapter *offload; struct omci_onu *onu; struct omci_data_binding binding; bool offload_vid_hold, offload_retry;} luna_omci;
static struct {
	struct {bool installed, alloc_bound, rides_omcc; u16 alloc, gem;} armed;
	bool alloc_dirty, queue_dirty, sid_dirty, stamp_dirty, gem_dirty;
	int error;
	struct { bool seen; } settle;
	u8 tcont;
} luna_data;
static u8 luna_data_qid = 32, luna_svc_queue[LUNA_SVC_N], luna_svc_tcont[LUNA_SVC_N];
static u16 luna_svc_gem[LUNA_SVC_N], luna_idle_alloc[LUNA_IDLE_TCONT_N], gpon_omcc_gem_port = 7;
static bool luna_idle_ready[LUNA_IDLE_TCONT_N], luna_idle_owned[LUNA_IDLE_TCONT_N];
static bool luna_svc_owned[LUNA_SVC_N], luna_svc_downstream[LUNA_SVC_N], luna_svc_ready[LUNA_SVC_N];
static u32 luna_svc_vid_flow[LUNA_SVC_VIDS];
static bool luna_hg1 = true, ready = true, managed;
static bool luna_gpon_data_ready(void) { return ready; }
static bool luna_packet_managed(void) { return managed; }
static u16 get_unaligned_be16(const u8 *p) { return ((u16)p[0] << 8) | p[1]; }

#include "readers.inc"
#include "gpon_omci_upstream_owner.inc"
#include "luna_upstream_owner.inc"

static void put(u8 *p, u16 n) { p[0] = n >> 8; p[1] = n; }
static struct omci_me_inst *entity(unsigned slot,u16 cls,u16 inst,u8 len)
{
	struct omci_me_inst *e = &onu.store[slot];

	*e = (struct omci_me_inst){.used = true, .class_id = cls, .inst = inst, .blen = len};
	return e;
}

static void service(unsigned base, u16 vid, u16 gem, unsigned index)
{
	struct omci_me_inst *e = entity(base, OMCI_ME_VLAN_TAG_FILTER, 1000+base, 26);

	put(e->body, vid);
	e->body[24] = 0x10;
	e->body[25] = 1;
	e = entity(base+1, OMCI_ME_MAC_BRIDGE_PORT, 1000+base, 6);
	e->body[3] = OMCI_BRIDGE_TP_GEM_IW;
	put(e->body+4, 2000+base);
	e = entity(base+2, OMCI_ME_GEM_IW_TP, 2000+base, 2);
	put(e->body, 3000+base);
	e = entity(base+3, OMCI_ME_GEM_CTP, 3000+base, 5);
	put(e->body, gem);
	put(e->body+2, 0x8000+index);
	e->body[4] = GPON_GEM_BIDIR;
}

static void expect(u16 vid, int sid, u16 gem, u16 alloc, u8 qid)
{
	struct luna_upstream_owner out = {.gem=65535};
	bool ok = luna_upstream_owner_locked(vid, &out);

	assert(ok == (sid >= 0));
	if (ok)
		assert(out.flow == sid && out.gem == gem && out.alloc == alloc && out.qid == qid);
	else
		assert(out.gem == 65535);
}

int main(void)
{
	unsigned slot = 7;
	u8 flow = LUNA_SVC_FLOW_FIRST + slot;
	#define NONE(v) expect((v), -1, 0, 0, 0)
	#define AUX() expect(200, flow, 262, 102, 37)
	#define WAN() expect(100, 1, 261, 101, 32)

	service(0,100,261,0); service(4,200,262,1);
	onu.cap.tcont_n = 2; onu.tcont_alloc_written=3;
	onu.tcont_alloc[0]=101; onu.tcont_alloc[1]=102;
	luna_omci.onu=&onu; put(onu.id.wan_vlan,100);
	luna_omci.binding=(struct omci_data_binding){.gem_present=true,.alloc_known=true,
		.gem_inst=3000,.gem_port=261,.alloc_id=101};
	luna_data.armed.installed=luna_data.armed.alloc_bound=true;
	luna_data.armed.gem=261; luna_data.armed.alloc=101;
	luna_data.tcont=8;
	luna_data.alloc_dirty=luna_data.queue_dirty=luna_data.sid_dirty=luna_data.stamp_dirty=luna_data.gem_dirty=true;
	luna_idle_owned[0]=luna_idle_ready[0]=luna_idle_owned[1]=luna_idle_ready[1]=true;
	luna_idle_alloc[0]=101; luna_idle_alloc[1]=102;
	luna_svc_owned[slot]=luna_svc_ready[slot]=true;
	luna_svc_tcont[slot]=9; luna_svc_queue[slot]=37; luna_svc_gem[slot]=262;
	luna_svc_vid_flow[0]=200u<<8|flow;
	WAN(); AUX(); NONE(0); NONE(4095); NONE(300);
	managed=true; NONE(100); NONE(200); managed=false;
	ready=false; NONE(100); NONE(200); ready=true;
	luna_omci.offload_vid_hold=true; NONE(100); NONE(200); luna_omci.offload_vid_hold=false;
	luna_omci.offload_retry=true; NONE(100); NONE(200); luna_omci.offload_retry=false;
	luna_data.error=-1; NONE(100); NONE(200); luna_data.error=0;
	luna_omci.binding.provisional=true; NONE(100); luna_omci.binding.provisional=false;
	luna_omci.binding.gem_inst++; NONE(100); luna_omci.binding.gem_inst--;
	luna_idle_ready[0]=false; NONE(100); luna_idle_ready[0]=true;
	luna_data.armed.rides_omcc=true; NONE(100); luna_data.armed.rides_omcc=false;
	luna_svc_vid_flow[1]=200u<<8|12; NONE(200); luna_svc_vid_flow[1]=0;
	luna_svc_downstream[slot]=true; NONE(200); luna_svc_downstream[slot]=false;
	luna_idle_alloc[1]=103; NONE(200); luna_idle_alloc[1]=102;
	luna_svc_queue[slot]=32; NONE(200); luna_svc_queue[slot]=37;
	luna_svc_vid_flow[0]=1u<<31; NONE(200);
	luna_svc_vid_flow[1]=200u<<8|flow; AUX();
	service(8,200,263,0); NONE(200); memset(&onu.store[8],0,4*sizeof(onu.store[0]));
	service(8,300,262,0); NONE(200); memset(&onu.store[8],0,4*sizeof(onu.store[0]));
	onu.store[6].used=false; NONE(200); onu.store[6].used=true;
	onu.store[7].body[4]=2; NONE(200); onu.store[7].body[4]=3;
	onu.store[4].body[24]=0; NONE(200); onu.store[4].body[24]=0x10;
	onu.store[4].body[25]=13; NONE(100); NONE(200); onu.store[4].body[25]=1;
	/* Withdraw, then reprovision the same VID onto a different CTP, physical queue and SID. */
	luna_svc_ready[slot]=false; NONE(200);
	luna_svc_owned[slot]=false; put(onu.store[7].body,263);
	slot=8; flow=LUNA_SVC_FLOW_FIRST+slot;
	luna_svc_owned[slot]=luna_svc_ready[slot]=true; luna_svc_tcont[slot]=9;
	luna_svc_queue[slot]=38; luna_svc_gem[slot]=263;
	NONE(200); luna_svc_vid_flow[1]=200u<<8|flow; expect(200,flow,263,102,38);
	WAN();
	puts("primary, auxiliary, ambiguity, withdrawal, and reassignment passed");
	return 0;
}
