/* SPDX-License-Identifier: GPL-2.0-only */
/* Production enqueue/poll and queue layout; protocol and capture consumers are
 * bounded adapters. This checks held bytes, not GPON MIC or wire framing. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
#define OMCI_LEN 48
#define static_assert _Static_assert
#define DEFINE_SPINLOCK(name) int name
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,y) ((x)=(y))
#define min_t(t,a,b) ((t)(a)<(t)(b)?(t)(a):(t)(b))
#define CONFIG_GPON_OLT_DIAG 1
#define CONFIG_GPON_OMCI_DIAG 1
#define GPON_OMCI_DIAG_LINE_MAX 160
#define GPON_MON_OMCI 1
#define GPON_MCAST_GEM 4095
#define pr_warn_ratelimited(...) ((void)0)
#define luna_log(...) ((void)0)
static unsigned assertions, scenarios, locks, work_calls, read_calls, monitors;
#define CHECK(x) do { assertions++; assert(x); } while(0)
enum { OMCI_ACCEPT_NONE, OMCI_ACCEPT_RESET, OMCI_ACCEPT_MUTATION };
struct omci_accepted { int kind; };
struct omci_onu { int unused; };
struct omci_data_binding { int unused; };
struct gpon_lat { u64 value; };
#include "queue_state.inc"
static struct omci_onu onu;
static bool luna_activation_ready, luna_mcast_ds_control;
static struct { u32 omci_ms, o5_ms; } luna_marks;
static struct { unsigned state, avc_sent; } luna_ploam;
static unsigned gpon_avc_sent, gpon_omcc_gem_port;
static int luna_omci_work, system_bh_highpri_wq, luna_olt_cap;
static u64 clock_ns;
static u8 input[OMCI_LEN], expected[OMCI_LEN];
static unsigned expected_len, pending_kind, kicks, snapshots, sends, turnarounds;
static unsigned withdrawals;
static void lock(void) { CHECK(!locks); locks++; }
static void unlock(void) { CHECK(locks == 1); locks--; }
#define spin_lock_irqsave(p,f) do { (void)(p); (f)=0; lock(); } while(0)
#define spin_unlock_irqrestore(p,f) do { (void)(p); (void)(f); unlock(); } while(0)
static u64 ktime_get_ns(void) { return ++clock_ns; }
static u64 ktime_get_boottime_ns(void) { return clock_ns; }
static u64 div_u64(u64 n, unsigned d) { return n/d; }
static void luna_mark(u32 *mark) { if (!*mark) *mark=1; }
static void queue_work(int wq, int *work)
{ CHECK(!locks); CHECK(work==&luna_omci_work); work_calls++; }
static void consume(const u8 *msg, unsigned len)
{
    /* An actual reader must never be given the old wire length for this
     * 48-byte object, including when diagnostics are compiled in. */
    CHECK(len <= OMCI_LEN); CHECK(len == expected_len);
    CHECK(!memcmp(msg,expected,len));
    for (unsigned i=len;i<OMCI_LEN;i++) CHECK(msg[i]==0);
    read_calls++;
}
static int omci_onu_input_ex(struct omci_onu *o, const u8 *p, unsigned n,
                             u8 *response, struct omci_accepted *accepted)
{
    CHECK(locks==1 && o==&onu); consume(p,n);
    accepted->kind=pending_kind;
    if (pending_kind) { memset(response,0x55,OMCI_LEN); return OMCI_LEN; }
    return 0;
}
static int omci_onu_owed_avc(struct omci_onu *o, u8 *out) { return 0; }
static int omci_mcast_ds_tag_control(struct omci_onu *o) { return 0; }
static void omci_onu_owed_avc_sent(struct omci_onu *o) {}
static void gpon_olt_capture_exchange(void *cap, u64 time, u8 state,
                                      const u8 *p, unsigned n, const u8 *r, int rn)
{ CHECK(locks==1); consume(p,n); }
static void omci_data_binding_snapshot(struct omci_onu *o, unsigned gem,
                                       unsigned mcast, void *binding)
{ CHECK(locks==1); snapshots++; }
static void luna_mon_frame(unsigned type, int direction, const u8 *p, unsigned n)
{
    u8 copy[OMCI_LEN];
    CHECK(!locks && type==GPON_MON_OMCI && !direction); consume(p,n);
    memcpy(copy,p,n); CHECK(!memcmp(copy,expected,n)); monitors++;
}
static int luna_omci_send(const u8 *p, int n)
{
    CHECK(!locks && n==OMCI_LEN && p[0]==0x55);
#ifndef HG1_OMCI_QUEUE_BEFORE
    CHECK(withdrawals==sends+1);
#endif
    sends++; return 0;
}
static void luna_packet_withdraw(void) { CHECK(!locks); withdrawals++; }
static void luna_omci_turnaround(u64 time)
{ CHECK(time && time<=clock_ns); turnarounds++; }
static int gpon_omci_is_bulk(const u8 *p, unsigned n) { consume(p,n); return 0; }
static int net_ratelimit(void) { return 1; }
static int gpon_omci_diag_line(const u8 *p, unsigned n, const u8 *r, int rn,
                              char *line, unsigned cap)
{ consume(p,n); return 0; }
static void luna_uni_apply_kick(void) { CHECK(!locks); kicks++; }
enum { GPON_O3_SERIAL = 3, GPON_O5_OPERATION = 5, GPON_O6_POPUP = 6, GPON_O7_EMERGENCY = 7 };
static bool luna_hg1, luna_loss_held, gpon_hold;
static bool luna_dis_inhibit, luna_dis_pin_pending;
static inline void luna_dis_applied(bool blocked) { luna_dis_inhibit = blocked; }

static u8 gpon_fsm_state;
static unsigned gpon_los_run, gpon_fsm_ticks, gpon_o5_entry_tick;
static unsigned long jiffies, gpon_rerange_start_j, gpon_rerange_last_log_j;
static unsigned gpon_rerange_cnt, gpon_last_outage_ms;
#define jiffies_to_msecs(n) (n)
#define msecs_to_jiffies(n) (n)
#define time_after(a,b) ((long)((b)-(a)) < 0)
#define GPON_GTC_DS_ONU_ID_STATUS 0
static void luna_loss_state_before(u8 st) { if (st != GPON_O5_OPERATION) luna_loss_held=true; }
static void luna_loss_state_after(u8 st) { if (st == GPON_O5_OPERATION) luna_loss_held=false; }
static void gpon_field(unsigned reg, unsigned hi, unsigned lo, u8 v) {}
static void luna_op_us_ploam_flush(void *ctx) { CHECK(luna_loss_held); }
static void o5loss_note(void) {}
static void o5loss_arm(void) {}
static void gpon_led_pon_set(u8 st) {}
static void hg1_huawei_cancel_clock_locked(void) { CHECK(locks==1); }
static bool lease_borrowed;
static unsigned retire_calls;
static int retire_result;
static bool luna_lease_read(void *out) { (void)out; return lease_borrowed; }
static bool luna_lease_model_write(u8 type) { return (type & 0x1f) == 8; }
static int luna_data_offload_quiesce(bool wait)
{
    CHECK(!locks && !wait);
    retire_calls++;
    if (!retire_result)
        lease_borrowed = false;
    return retire_result;
}
#include "queue_functions.inc"
#include "queue_fsm.inc"

static void reset(void)
{
    CHECK(!locks);
    memset(&luna_omci,0,sizeof(luna_omci));
    luna_omci.onu=&onu; luna_omci.cookie=&onu; luna_activation_ready=true;
    work_calls=read_calls=monitors=0; pending_kind=kicks=snapshots=sends=turnarounds=0;
    withdrawals=0; lease_borrowed=false; retire_result=0; retire_calls=0;
    luna_hg1=true; luna_loss_held=false; gpon_fsm_state=GPON_O5_OPERATION;
    luna_marks.omci_ms=0;
    for (unsigned i=0;i<OMCI_LEN;i++) input[i]=(u8)(i^0xa5);
}
static void expect(unsigned wire_len)
{
    expected_len=wire_len<OMCI_LEN?wire_len:OMCI_LEN;
    memset(expected,0,sizeof(expected)); memcpy(expected,input,expected_len);
}
static void length_cases(void)
{
    /* All lengths accepted by the public enqueue API, with only the retained
     * prefix addressable in the test source object. Sanitizers bound reads. */
    for (unsigned len=0;len<=65535;len++) {
        reset(); expect(len);
        memset(luna_omci.queue,0xcc,sizeof(luna_omci.queue));
        CHECK(!luna_omci_enqueue(&onu,input,len));
        CHECK(luna_omci.count==1 && luna_omci.queued==1 && work_calls==1);
        luna_omci_poll();
        CHECK(!luna_omci.count && monitors==1 && read_calls==5);
        CHECK(luna_omci.queue[0].len==expected_len);
#ifndef HG1_OMCI_QUEUE_BEFORE
        CHECK(luna_omci.oversize==(len>OMCI_LEN));
#endif
        CHECK(luna_marks.omci_ms && !sends && !withdrawals); scenarios++;
    }
}
static void queue_cases(void)
{
    reset(); expect(49);
    /* Every physical queue head, full queue and budget-limited draining. */
    for (unsigned start=0;start<LUNA_OMCI_QUEUE_LEN;start++) {
        luna_omci.head=start;
        for (unsigned i=0;i<LUNA_OMCI_QUEUE_LEN;i++)
            CHECK(!luna_omci_enqueue(&onu,input,49));
        unsigned queued=luna_omci.queued, work=work_calls, consumed=monitors;
        CHECK(luna_omci_enqueue(&onu,input,65535)==-ENOSPC);
        CHECK(luna_omci.queued==queued && work_calls==work && luna_omci.overflow==start+1);
#ifndef HG1_OMCI_QUEUE_BEFORE
        CHECK(luna_omci.oversize==queued);
#endif
        while (luna_omci.count) {
            unsigned before=luna_omci.count;
            luna_omci_poll(); CHECK(luna_omci.count==before-LUNA_OMCI_POLL_BUDGET);
        }
        CHECK(monitors==consumed+LUNA_OMCI_QUEUE_LEN && luna_omci.head==start);
        scenarios++;
    }
    reset(); expect(49);
    CHECK(!luna_omci_enqueue(&onu,input,49));
    CHECK(!luna_omci_enqueue(&onu,input,49));
    pending_kind=OMCI_ACCEPT_RESET; gpon_avc_sent=luna_ploam.avc_sent=7;
    luna_omci_poll();
    CHECK(luna_omci.count==1 && luna_omci.resets==1 && luna_omci.accepted==1);
    CHECK(monitors==1 && kicks==1 && snapshots==1 && sends==1 && turnarounds==1);
    CHECK(!gpon_avc_sent && !luna_ploam.avc_sent);
    pending_kind=OMCI_ACCEPT_MUTATION; luna_omci_poll();
    CHECK(!luna_omci.count && luna_omci.resets==1 && luna_omci.accepted==2);
    CHECK(monitors==2 && kicks==2 && snapshots==2 && sends==2); scenarios++;
}
#ifndef HG1_OMCI_QUEUE_BEFORE
static void mutation_waits_for_retirement(void)
{
    reset(); input[2] = 0x48; expect(OMCI_LEN);
    lease_borrowed=true; pending_kind=OMCI_ACCEPT_MUTATION;
    CHECK(!luna_omci_enqueue(&onu,input,OMCI_LEN));
    retire_result=-EAGAIN; luna_omci_poll();
    CHECK(retire_calls==1 && luna_omci.count==1 && !luna_omci.head);
    CHECK(!luna_omci.accepted && !monitors && !sends && !read_calls);
    retire_result=-EIO; luna_omci_poll();
    CHECK(retire_calls==2 && luna_omci.count==1 && !luna_omci.head);
    CHECK(!luna_omci.accepted && !monitors && !sends && !read_calls);
    retire_result=0; luna_omci_poll();
    CHECK(retire_calls==3 && !luna_omci.count && luna_omci.head==1);
    CHECK(luna_omci.accepted==1 && monitors==1 && sends==1);
    scenarios++;
}
#endif
static void loss_with_pending_requests(void)
{
    reset();
    expect(OMCI_LEN);
    pending_kind=OMCI_ACCEPT_MUTATION;
    CHECK(!luna_omci_enqueue(&onu,input,OMCI_LEN));
    CHECK(!luna_omci_enqueue(&onu,input,OMCI_LEN));

    /* The IRQ has inhibited TX while the FSM still reports O5. */
    luna_loss_held=true;
    CHECK(luna_omci_enqueue(&onu,input,OMCI_LEN)==-ESHUTDOWN);
    luna_omci_poll();
    CHECK(luna_omci.count==2 && !luna_omci.accepted);
    CHECK(!sends && !withdrawals && !snapshots && !read_calls && !turnarounds);

    /* The real O5 exit discards both old requests before a directed POPUP
     * can restart service. Only the new request may mutate the MIB or reply. */
    gpon_fsm_set_state(GPON_O6_POPUP);
    CHECK(!luna_omci.count && !luna_omci.head && luna_omci.closed==3);
    CHECK(luna_omci_enqueue(&onu,input,OMCI_LEN)==-ESHUTDOWN);
    gpon_fsm_set_state(GPON_O5_OPERATION);
    luna_omci_poll();
    CHECK(!luna_omci.accepted && !sends && !withdrawals && !read_calls);
    CHECK(!luna_omci_enqueue(&onu,input,OMCI_LEN));
    luna_omci_poll();
    CHECK(luna_omci.accepted==1 && sends==1 && turnarounds==1);
    CHECK(snapshots==1 && withdrawals==1 && !luna_omci.count);
    scenarios++;
}
static void rejection_cases(void)
{
    reset(); CHECK(luna_omci_enqueue(&onu,NULL,48)==-EINVAL);
    CHECK(luna_omci_enqueue(&onu,input,65536)==-EINVAL);
    CHECK(luna_omci_enqueue(&onu,input,~0u)==-EINVAL);
    CHECK(!luna_omci.closed && !work_calls && !luna_omci.count); scenarios+=3;
    CHECK(luna_omci_enqueue(input,input,49)==-ESHUTDOWN);
    luna_activation_ready=false; CHECK(luna_omci_enqueue(&onu,input,49)==-ESHUTDOWN);
    luna_activation_ready=true; luna_omci.onu=NULL;
    CHECK(luna_omci_enqueue(&onu,input,49)==-ESHUTDOWN);
    CHECK(luna_omci.closed==3 && !luna_omci.queued && !work_calls && !luna_omci.count);
#ifndef HG1_OMCI_QUEUE_BEFORE
    CHECK(!luna_omci.oversize);
#endif
    luna_omci_poll(); CHECK(!read_calls && !monitors && !locks); scenarios+=3;
}
static void result(unsigned n, const char *label)
{
    char text[80], digits[16]; unsigned i=0,j=0;
    while(label[j]) { text[j]=label[j]; j++; }
    do { digits[i++]='0'+n%10; n/=10; } while(n);
    while(i) text[j++]=digits[--i];
    text[j]=0; puts(text);
}
int main(void)
{
    length_cases(); queue_cases(); rejection_cases(); loss_with_pending_requests();
#ifndef HG1_OMCI_QUEUE_BEFORE
    mutation_waits_for_retirement();
#endif
    result(assertions,"OMCI queue assertions: ");
    result(scenarios,"OMCI queue scenarios: "); return 0;
}
