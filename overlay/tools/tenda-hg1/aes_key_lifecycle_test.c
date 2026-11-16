/* SPDX-License-Identifier: GPL-2.0-only */
/* Actual PLOAM decoder, key service and Luna register functions. The MMIO
 * boundary models completion and FIFO admission, not physical AES silicon. */
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdarg.h>
#include "gpon_ploam.h"

#define BIT(n) (1u << (n))
#define ARRAY_SIZE(a) (sizeof(a)/sizeof((a)[0]))
#define READ_ONCE(a) (a)
#define WRITE_ONCE(a, b) ((a) = (b))
#define CHECK(x) do { checks++; assert(x); } while (0)
#define GPON_GTC_DS_SUPERFRAME_CNT 0x1048
#define GPON_AES_KEY_SWITCH_TIME 0x3014
#define GPON_GTC_US_PLOAM_IND 0x50c0
#define GPON_GTC_US_PLOAM_DATA 0x50e0
#define GPON_GTC_US_PLOAM_CFG 0x5100
#define GPON_US_PLM_TYPE_SHIFT 8
#define GPON_US_PLM_ENQ BIT(0)
#define GPON_US_PLM_URG_FULL BIT(4)
#define GPON_US_PLM_URG_EMPTY BIT(5)
#define GPON_US_PLM_NRM_FULL BIT(6)
#define GPON_US_PLM_NRM_EMPTY BIT(7)
#define GPON_US_PLM_CFG_REST 0x13
#define GPON_OLT_US 1
#define pr_warn_ratelimited(...) do { } while (0)
static void luna_log(const char *format, ...) { }

static unsigned checks, cases, delays, reads, writes, bank_starts, key_words;
static unsigned rng_calls, generation, key_messages, ack_messages, captures;
static unsigned switch_writes, tx_budget, word_number;
static int pending_word;
static unsigned pending_delay, completion_delay;
static bool delayed_index_wrong, delayed_park_invalid;
static bool observing_registers, advance_sample_frame;
#ifndef __mips__
static unsigned aes_lock_depth, optical_lock_depth;
static bool proc_sampling, luna_stopping;
static int luna_fsm_lock, bosa_lock;
#endif
static int bad_word, fault_kind, fault_enabled, busy, entropy_ready, ploam_tx_dbg;
static bool luna_activation_ready, luna_data_admitted, luna_ds_crypto_ready;
static unsigned luna_us_ploam_full_drops;
static u32 regs[0x5204 / 4];
static unsigned gate_calls, gate_frame_advance;
static int gate_error;
static bool offload_lookup;
/* The actual gate/cleanup callback runs in test_offload_retire.py. Here its
 * boundary can refuse a request or let the superframe advance while closing. */
static int luna_data_offload_block(void)
{
    gate_calls++;
    if(gate_error)return gate_error;
    offload_lookup=false;
    regs[0x1048/4]=(regs[0x1048/4]+gate_frame_advance)&0x3fffffff;
    gate_frame_advance=0;
    return 0;
}
static u16 bank[8];
static u8 messages[6][12];
static bool completed[8];
static struct gpon_ploam onu;
enum { NONE, CANCEL_DROP, COUNTER_BACK, DATA_DROP, WORD_TIMEOUT, BANK_WRONG, INDEX_WRONG, ARM_DROP, ARM_EXPIRES, WORD_FINAL };

static u32 gpon_rd(u32 off)
{
    CHECK(!(off & 3) && off < sizeof(regs)); reads++;
    if(observing_registers) {
        CHECK(off==0x1048 || off==0x3010 || off==0x3014 || off==0x3020);
        /* In particular, no sample is allowed to read the key-data register. */
        CHECK(off!=0x3024);
#ifndef __mips__
        if(proc_sampling)CHECK(optical_lock_depth==1 && aes_lock_depth==1);
#endif
    }
    if (off == 0x50c0) return regs[off / 4] | (busy ? 1 : 0) |
        (!tx_budget ? BIT(4) : 0);
    u32 value=regs[off/4];
    if(advance_sample_frame && off==0x1048)
        regs[off/4]=(value&0xc0000000)|((value+1)&0x3fffffff);
    return value;
}
static void gpon_wr(u32 off, u32 value)
{
    if(off==0x3010 || off==0x3020 || off==0x3024)CHECK(!offload_lookup);
    CHECK(!(off & 3) && off < sizeof(regs)); writes++;
    if (off == 0x3014) {
        switch_writes++;
        if (fault_enabled && (fault_kind == CANCEL_DROP || fault_kind == ARM_DROP)) return;
        if (fault_enabled && fault_kind == COUNTER_BACK)
            regs[0x1048 / 4] = (value - 5) & 0x3fffffff;
        if (fault_enabled && fault_kind == ARM_EXPIRES)
            regs[0x1048 / 4] = value & 0x3fffffff;
    }
    if (off == 0x3010 && (value & BIT(15))) {
        bank_starts++; word_number = 0; memset(completed, 0, sizeof(completed));
        if (fault_enabled && fault_kind == BANK_WRONG) value |= BIT(14);
    }
    if (off == 0x3024 && fault_enabled && fault_kind == DATA_DROP &&
        (int)word_number == bad_word) return;
    regs[off / 4] = value;
    if (off == 0x50c0) regs[off / 4] &= ~BIT(4); /* fullness is read-only */
    if (off == 0x3020 && (value & BIT(15))) {
        unsigned word = value & 7;
        key_words++; word_number++;
        if (fault_enabled && fault_kind == WORD_TIMEOUT && (int)word == bad_word) return;
        if (fault_enabled && fault_kind == WORD_FINAL && (int)word == bad_word) {
            pending_word=word;pending_delay=0;return;
        }
        bank[word] = regs[0x3024 / 4] & 0xffff; completed[word] = true;
        regs[off / 4] |= BIT(14);
        if (fault_enabled && fault_kind == INDEX_WRONG && (int)word == bad_word)
            regs[off / 4] ^= 1;
    }
    if (off == 0x50c0 && (value & 1)) {
        u8 message[12];
        CHECK(!busy && tx_budget && luna_activation_ready);
        for (unsigned i = 0; i < 6; i++) {
            u32 w = regs[(0x50e0 + i * 4) / 4];
            message[2 * i] = w >> 8; message[2 * i + 1] = w;
        }
        if (message[1] == 5) {
            CHECK(key_messages < 6 && onu.key_staged);
            for (unsigned i = 0; i < 8; i++) CHECK(completed[i]);
            for (unsigned i = 0; i < 4; i++)
                CHECK(bank[4 * message[3] + i] ==
                      (((u16)message[4 + 2 * i] << 8) | message[5 + 2 * i]));
            memcpy(messages[key_messages++], message, 12);
        } else { CHECK(message[1] == 9); ack_messages++; }
        tx_budget--; regs[off / 4] &= ~1u;
    }
}
static void gpon_field(u32 off, unsigned hi, unsigned lo, u32 value)
{
    u32 mask = (~0u >> (31 - hi)) & (~0u << lo);
    gpon_wr(off, (gpon_rd(off) & ~mask) | ((value << lo) & mask));
}
static void udelay(unsigned us)
{
    delays+=us;
    if(pending_word>=0) {
        pending_delay+=us;
        if(pending_delay>=completion_delay) {
            bank[pending_word]=regs[0x3024/4]&0xffff;completed[pending_word]=true;
            regs[0x3020/4]|=BIT(14);
            if(delayed_index_wrong)regs[0x3020/4]^=1;
            if(delayed_park_invalid)regs[0x3014/4]^=1;
            pending_word=-1;
        }
    }
}
static bool rng_is_initialized(void) { return entropy_ready; }
static void get_random_bytes(u8 *out, unsigned len)
{
    CHECK(entropy_ready && len == 16); rng_calls++; generation++;
    for (unsigned i = 0; i < len; i++) out[i] = (generation * 17 + i * 29) & 255;
}
static void luna_ploam_capture(int dir, const u8 *m, unsigned len)
{ CHECK(dir == GPON_OLT_US && len == 12); captures++; }
static unsigned gpon_us_misc_cnt(int n) { return (unsigned)n; }
#include "luna_aes.inc"
#include "luna_aes_observe.inc"
static bool hg1_huawei_failed(void) { return false; }
#ifndef __mips__
#define spin_lock_bh(lock) do {(void)(lock);CHECK(!aes_lock_depth++);} while(0)
#define spin_unlock_bh(lock) do {(void)(lock);CHECK(aes_lock_depth--==1);} while(0)
#define mutex_lock(lock) do {(void)(lock);CHECK(!optical_lock_depth++ && !aes_lock_depth);} while(0)
#define mutex_unlock(lock) do {(void)(lock);CHECK(optical_lock_depth--==1 && !aes_lock_depth);} while(0)
#define luna_ploam onu
struct seq_file {char data[1024];unsigned count;};
static void seq_printf(struct seq_file *s,const char *format,...) __attribute__((format(printf,2,3)));
static void seq_printf(struct seq_file *s,const char *format,...)
{
    va_list ap;CHECK(!aes_lock_depth && optical_lock_depth==1);va_start(ap,format);
    int n=vsnprintf(s->data+s->count,sizeof(s->data)-s->count,format,ap);va_end(ap);
    CHECK(n>=0 && (unsigned)n<sizeof(s->data)-s->count);s->count+=n;
}
static void seq_puts(struct seq_file *s,const char *text) {seq_printf(s,"%s",text);}
#endif
#include "key_driver.inc"

static void state(void *s, enum gpon_ostate st) { }
static void below(void *s) { luna_data_admitted = false; }
static void set_onu(void *s, u8 id) { }
static const struct gpon_ploam_cfg cfg = {0};
static const struct gpon_ploam_ops ops = {
    .ploam_tx = luna_op_ploam_tx, .rng = luna_op_rng,
    .aes_cancel_switch = luna_op_aes_cancel_switch,
    .aes_stage_key = luna_op_aes_stage_key, .aes_arm_switch = luna_op_aes_arm_switch,
    .set_hw_state = state, .on_below_o5 = below, .set_hw_onu_id = set_onu,
};
static void reset(void)
{
    memset(regs, 0, sizeof(regs)); memset(bank, 0, sizeof(bank));
    memset(messages, 0, sizeof(messages)); memset(completed, 0, sizeof(completed));
    memset(&onu, 0, sizeof(onu)); onu.ops = &ops; onu.cfg = &cfg;
    onu.onu_id = 7; onu.state = GPON_O5_OPERATION; onu.aes_switch_time = ~0u;
    memcpy(onu.sn, "TEST1234", 8);
    delays = reads = writes = bank_starts = key_words = rng_calls = generation = 0;
    key_messages = ack_messages = captures = switch_writes = word_number = 0;
    fault_kind = fault_enabled = busy = ploam_tx_dbg = 0; bad_word = -1;
    pending_word=-1;pending_delay=0;
    completion_delay=1000;delayed_index_wrong=delayed_park_invalid=false;
    observing_registers=advance_sample_frame=false;
#ifndef __mips__
    aes_lock_depth=optical_lock_depth=0;proc_sampling=luna_stopping=false;
#endif
    entropy_ready = 1; tx_budget = 1000;
    luna_activation_ready = luna_data_admitted = luna_ds_crypto_ready = true;
    luna_aes_faults = 0; luna_aes_parked = false;
    gate_calls=gate_frame_advance=0;gate_error=0;offload_lookup=true;
    regs[0x1048 / 4] = 100;
    regs[0x3014 / 4] = 0xc0008000;
    regs[0x3024 / 4] = 0xa5a50000;
    cases++;
}
static int message(u8 destination, u8 type, u32 frame)
{
    u8 m[13] = {destination, type, frame >> 24, frame >> 16, frame >> 8, frame};
    return gpon_ploam_ds(&onu, m, sizeof(m), 100);
}
static int request(void) { return message(7, PLM_DS_REQUEST_KEY, 0); }
static void wire_key(void)
{
    CHECK(key_messages == 6 && onu.key_report_pos == 6 && !onu.key_pending);
    for (unsigned i = 0; i < 6; i++) {
        CHECK(messages[i][0] == 7 && messages[i][1] == 5 &&
              messages[i][2] == onu.key_index && messages[i][3] == i % 2);
        CHECK(!memcmp(messages[i] + 4, onu.aes_key + (i % 2) * 8, 8));
    }
    CHECK((regs[0x3014 / 4] >> 30) == 3);
    CHECK((regs[0x3024 / 4] >> 16) == 0xa5a5);
    CHECK(luna_gpon_data_ready());
}
static void generations(void)
{
    /* Index wraps are valid. The same frame belongs to a new generation and
     * must be programmed again, even when its numerical value is unchanged. */
    for (unsigned index = 0; index < 256; index++) {
        reset(); onu.key_index = index;
        CHECK(request() == 6); wire_key();
        CHECK(onu.key_index == (u8)(index + 1) && rng_calls == 1);
        CHECK(message(7, 0x13, 1000) == 1 && onu.aes_switch_time == 1000);
        unsigned before = switch_writes;
        CHECK(message(255, 0x13, 0xc00003e8) == 1 && switch_writes == before);
        CHECK(!gpon_ploam_poll_keys(&onu) && switch_writes == before);
        key_messages = 0;
        CHECK(request() == 6 && onu.aes_switch_time == ~0u);
        CHECK(rng_calls == 2 && onu.key_index == (u8)(index + 2)); wire_key();
        before = switch_writes;
        CHECK(message(7, 0x13, 1000) == 1 && switch_writes == before + 1);
    }
    for (unsigned dest = 0; dest < 256; dest++) if (dest != 7) {
        reset(); CHECK(!message(dest, 0x0d, 0));
        CHECK(!writes && !rng_calls && !onu.key_pending);
        if (dest != 255) CHECK(!message(dest, 0x13, 500) && !writes);
    }
}
static void deferred(void)
{
    reset(); entropy_ready = 0;
    CHECK(!request() && onu.key_pending && !onu.key_generated && !onu.key_staged);
    CHECK(!rng_calls && !key_words && !key_messages && !onu.key_index);
    CHECK(!gpon_ploam_poll_provision(&onu, 100) && !key_messages);
    entropy_ready = 1;
    CHECK(gpon_ploam_poll_provision(&onu, 100) == 6); wire_key();
    for (unsigned budget = 0; budget < 6; budget++) {
        reset(); tx_budget = budget;
        CHECK(request() == (int)budget && onu.key_report_pos == budget);
        CHECK(onu.key_staged && onu.key_pending && rng_calls == 1);
        unsigned words = key_words;
        tx_budget = 1000;
        if (budget < 2) {
            unsigned before = switch_writes;
            CHECK(message(7, 0x13, 900) == 1 && switch_writes == before);
        } else {
            CHECK(message(7, 0x13, 900) == 1 && onu.aes_switch_time == 900);
        }
        CHECK(gpon_ploam_poll_keys(&onu) == (int)(6 - budget));
        CHECK(key_words == words && rng_calls == 1); wire_key();
        CHECK(onu.tx_total == key_messages + ack_messages);
    }
    reset(); busy = 1;
    CHECK(!request() && !key_messages && onu.key_pending);
    CHECK(delays == 5000 && !regs[0x50e0 / 4]);
    busy = 0; CHECK(gpon_ploam_poll_keys(&onu) == 6); wire_key();
    reset(); luna_activation_ready = false;
    CHECK(!request() && !key_messages && !reads && !writes);
    luna_activation_ready = true; CHECK(gpon_ploam_poll_keys(&onu) == 6); wire_key();
}
static void register_observation(void)
{
    for(unsigned bits=0;bits<8;bits++) {
        reset();regs[0x1048/4]=0xc1234567;regs[0x3014/4]=0xf7654321;
        regs[0x3010/4]=0xa5a58000|((bits&4)?BIT(14):0);
        regs[0x3020/4]=0x5a5a0007|((bits&2)?BIT(14):0)|((bits&1)?BIT(7):0);
        struct luna_aes_register_sample sample;
        unsigned rd=reads,wr=writes;observing_registers=true;
        CHECK(luna_aes_sample_registers(&sample));observing_registers=false;
        CHECK(reads==rd+5 && writes==wr);
        CHECK(sample.frame_before==0x01234567 && sample.frame_after==0x01234567);
        CHECK(sample.comparator==0x37654321 && sample.key_use_ind==!!(bits&1));
        CHECK(sample.config_active==!!(bits&4) && sample.write_complete==!!(bits&2));
        CHECK(!luna_aes_faults && !luna_aes_parked && luna_gpon_data_ready());
    }
    reset();struct luna_aes_register_sample sample,before;
    memset(&sample,0xa5,sizeof(sample));before=sample;luna_activation_ready=false;
    CHECK(!luna_aes_sample_registers(&sample) && !memcmp(&sample,&before,sizeof(sample)));
    CHECK(!reads && !writes);
    luna_activation_ready=true;CHECK(!luna_aes_sample_registers(NULL) && !reads && !writes);
    reset();regs[0x1048/4]=0xffffffff;advance_sample_frame=true;observing_registers=true;
    CHECK(luna_aes_sample_registers(&sample));observing_registers=false;
    CHECK(sample.frame_before==0x3fffffff && sample.frame_after==0 && !writes);
#ifndef __mips__
    /* Actual proc formatter: do not format while holding FSM exclusion and
     * do not read powered-down registers or expose key bytes. */
    reset();struct seq_file out={0};luna_activation_ready=false;
    CHECK(!luna_aes_proc_show(&out,NULL));
    CHECK(strstr(out.data,"aes_registers: available=0") && !reads && !writes && !aes_lock_depth && !optical_lock_depth);
    reset();memset(&out,0,sizeof(out));observing_registers=proc_sampling=true;
    regs[0x1048/4]=123;regs[0x3014/4]=456;regs[0x3010/4]=0;regs[0x3020/4]=BIT(7)|BIT(14);
    CHECK(!luna_aes_proc_show(&out,NULL));observing_registers=proc_sampling=false;
    CHECK(strstr(out.data,"available=1 frame_before=123 frame_after=123 comparator=456"));
    CHECK(strstr(out.data,"key_use_ind=1 config_active=0 write_complete=1 key_index=0"));
    CHECK(reads==5 && !writes && !aes_lock_depth && !optical_lock_depth);
    reset();memset(&out,0,sizeof(out));luna_stopping=true;
    CHECK(luna_aes_proc_show(&out,NULL)==-ESHUTDOWN);
    CHECK(!reads && !writes && !out.count && !aes_lock_depth && !optical_lock_depth);
#endif
}

static void final_completion_sample(void)
{
    const unsigned times[]={1,5,500,995,996,999,1000};
    for(unsigned word=0;word<8;word++)for(unsigned t=0;t<sizeof(times)/sizeof(times[0]);t++) {
        reset();fault_enabled=1;fault_kind=WORD_FINAL;bad_word=word;completion_delay=times[t];
        /* Completion arrives during the final permitted delay. It must be
         * observed before reporting timeout or enqueueing key fragments. */
        CHECK(request()==6);
        CHECK(delays==((times[t]+4)/5)*5 && delays<=1000 && pending_word==-1 && key_words==8);
        CHECK(luna_gpon_data_ready() && !luna_aes_faults);wire_key();
    }
    for(unsigned word=0;word<8;word++)for(unsigned bad=0;bad<3;bad++) {
        reset();fault_enabled=1;fault_kind=WORD_FINAL;bad_word=word;
        if(bad==0)completion_delay=1005;
        if(bad==1)delayed_index_wrong=true;
        if(bad==2)delayed_park_invalid=true;
        CHECK(!request() && !onu.key_staged && !key_messages && onu.key_pending);
        CHECK(delays==1000 && !luna_gpon_data_ready() && (luna_aes_faults&LUNA_AES_LOAD_FAULT));
        if(bad==0)CHECK(pending_word==(int)word);
        else CHECK(pending_word==-1);
    }
}

static void rejected_schedule(void)
{
    const u32 counters[]={0,1,100,0x1fffffff,0x20000000,0x3ffffffe,0x3fffffff};
    for(unsigned c=0;c<sizeof(counters)/sizeof(counters[0]);c++)
    for(unsigned phase=0;phase<3;phase++)for(unsigned bad=0;bad<4;bad++) {
        reset();regs[0x1048/4]=counters[c];CHECK(request()==6);
        u32 old=(counters[c]+2000)&LUNA_AES_FRAME_MASK;
        if(phase)CHECK(message(7,PLM_DS_KEY_SWITCH,old)==1 && onu.aes_switch_time==old);
        if(phase==2)regs[0x1048/4]=(counters[c]+3000)&LUNA_AES_FRAME_MASK;
        u32 now=regs[0x1048/4];
        const u32 invalid[]={now,(now-1)&LUNA_AES_FRAME_MASK,
            (now+(1u<<29))&LUNA_AES_FRAME_MASK,(now+(1u<<29)+1)&LUNA_AES_FRAME_MASK};
        u32 compare=regs[0x3014/4],software=onu.aes_switch_time;
        u32 faults=luna_aes_faults,park=luna_aes_park_frame;
        bool parked=luna_aes_parked;
        unsigned before=switch_writes,errors=onu.key_errors;
        CHECK(luna_gpon_data_ready());
        CHECK(message(7,PLM_DS_KEY_SWITCH,invalid[bad])==1);
        CHECK(onu.key_errors==errors+1 && onu.aes_switch_time==software);
        CHECK(switch_writes==before && regs[0x3014/4]==compare);
        /* A rejected request did not touch hardware or the retained plan.
         * It must not poison readiness or silently discard valid parking. */
        CHECK(luna_gpon_data_ready());
        CHECK(luna_aes_faults==faults && luna_aes_parked==parked && luna_aes_park_frame==park);
        CHECK(!gpon_ploam_poll_keys(&onu) && luna_gpon_data_ready());
        if(phase)CHECK(message(7,PLM_DS_KEY_SWITCH,old)==1 && luna_gpon_data_ready());
    }
    /* A later malformed request cannot clear an actual uncertain write. */
    reset();CHECK(request()==6);CHECK(message(7,PLM_DS_KEY_SWITCH,1000)==1);
    fault_enabled=1;fault_kind=ARM_DROP;
    CHECK(message(7,PLM_DS_KEY_SWITCH,2000)==1 && onu.aes_switch_time==1000);
    CHECK(!luna_gpon_data_ready() && (luna_aes_faults&LUNA_AES_ARM_FAULT));
    CHECK(message(7,PLM_DS_KEY_SWITCH,99)==1 && !luna_gpon_data_ready());
    fault_enabled=0;
    CHECK(message(7,PLM_DS_KEY_SWITCH,3000)==1 && luna_gpon_data_ready());
    /* Expiry after the comparator write is uncertain, unlike preflight. */
    reset();CHECK(request()==6);fault_enabled=1;fault_kind=ARM_EXPIRES;
    CHECK(message(7,PLM_DS_KEY_SWITCH,500)==1 && onu.aes_switch_time==~0u);
    CHECK(!luna_gpon_data_ready() && (luna_aes_faults&LUNA_AES_ARM_FAULT));
}

static void failures(void)
{
    const int faults[] = {CANCEL_DROP, COUNTER_BACK, DATA_DROP, WORD_TIMEOUT, BANK_WRONG, INDEX_WRONG};
    for (unsigned f = 0; f < sizeof(faults)/sizeof(faults[0]); f++)
        for (int word = 0; word < 8; word++) {
            reset(); fault_kind = faults[f]; fault_enabled = 1; bad_word = word;
            CHECK(!request() && !onu.key_staged && onu.key_pending && !key_messages);
            CHECK(!luna_gpon_data_ready() && luna_aes_faults);
            if (fault_kind == CANCEL_DROP || fault_kind == COUNTER_BACK)
                CHECK(!key_words && !rng_calls && !onu.key_generated);
            if (fault_kind == WORD_TIMEOUT) CHECK(key_words == (unsigned)word + 1 && delays == 1000);
            unsigned rng_before = rng_calls;
            fault_enabled = 0;
            CHECK(gpon_ploam_poll_keys(&onu) == 6); wire_key();
            CHECK(rng_calls == (rng_before ? rng_before : 1));
        }
    reset(); CHECK(request() == 6); fault_kind = ARM_DROP; fault_enabled = 1;
    CHECK(message(7, 0x13, 999) == 1 && onu.aes_switch_time == ~0u);
    CHECK(!luna_gpon_data_ready() && (luna_aes_faults & LUNA_AES_ARM_FAULT));
    fault_enabled = 0;
    CHECK(message(7, 0x13, 999) == 1 && onu.aes_switch_time == 999);
    CHECK(luna_gpon_data_ready());
    CHECK(gpon_aes_arm_switch(0x40000000) == -EINVAL && luna_gpon_data_ready());
    for (unsigned i = 0; i < 3; i++) {
        reset(); CHECK(request() == 6);
        unsigned before = switch_writes;
        const u32 past[] = {99, 100, 0x20000064};
        CHECK(gpon_aes_arm_switch(past[i]) == -ETIME && luna_gpon_data_ready());
        CHECK(switch_writes == before);
    }
    reset(); CHECK(request() == 6);
    regs[0x1048 / 4] = 0x3ffffffe;
    CHECK(message(7, 0x13, 0) == 1 && onu.aes_switch_time == 0);
    CHECK(luna_gpon_data_ready());
}
static void lifetime(void)
{
    const u32 frames[] = {0, 1, 2, 0x1fffffff, 0x20000000, 0x3ffffffe, 0x3fffffff};
    for (unsigned i = 0; i < sizeof(frames)/sizeof(frames[0]); i++) {
        reset(); regs[0x1048 / 4] = frames[i];
        CHECK(request() == 6); wire_key();
        CHECK((regs[0x3014 / 4] & 0x3fffffff) == ((frames[i]-1) & 0x3fffffff));
        regs[0x1048 / 4] = (frames[i] + 100) & 0x3fffffff;
        CHECK(!gpon_ploam_poll_keys(&onu));
        CHECK((regs[0x3014 / 4] & 0x3fffffff) == ((frames[i]+99) & 0x3fffffff));
    }
    reset(); tx_budget = 1; CHECK(request() == 1);
    tx_budget = 1000;
    CHECK(!message(7, PLM_DS_DEACTIVATE_ONU, 0));
    CHECK(!onu.key_pending && !onu.key_generated && !onu.key_staged && !onu.key_report_pos);
    for (unsigned i = 0; i < 16; i++) CHECK(!onu.aes_key[i]);
    unsigned before = writes;
    CHECK(!gpon_ploam_poll_keys(&onu) && writes == before);
    reset(); CHECK(request() == 6);
    /* Optical recovery requests re-registration with the same staged serial.
     * The public setter must mark that request even when its bytes match. */
    u8 same_sn[8];
    memcpy(same_sn, onu.sn, sizeof(same_sn));
    gpon_ploam_set_sn(&onu, same_sn);
    CHECK(onu.sn_changed);
    CHECK(!gpon_ploam_sn_changed(&onu, 500) && !onu.key_pending && !onu.key_staged);
    CHECK(onu.state == GPON_O1_INITIAL && onu.onu_id == 0xff && !onu.omcc_installed);
    reset(); CHECK(request() == 6);
    onu.state = GPON_O6_POPUP;
    CHECK(!gpon_ploam_poll_keys(&onu) && onu.key_staged);
}
static void number(unsigned n)
{
    char out[16]; unsigned i = sizeof(out) - 1; out[i] = 0;
    do { out[--i] = '0' + n % 10; n /= 10; } while (n);
    puts(out + i);
}
static void independent_gate(void)
{
    const int errors[]={-EIO,-EAGAIN,-ENODEV};
    for(unsigned i=0;i<ARRAY_SIZE(errors);i++) {
        reset();gate_error=errors[i];unsigned before=writes;
        CHECK(gpon_aes_cancel_switch()==errors[i] && writes==before);
        CHECK(luna_aes_faults&LUNA_AES_CANCEL_FAULT);
        CHECK(offload_lookup && !luna_gpon_data_ready());

        reset();CHECK(request()==6);offload_lookup=true;gate_error=errors[i];before=writes;
        CHECK(gpon_aes_stage_key(onu.aes_key)==errors[i] && writes==before);
        CHECK((luna_aes_faults&LUNA_AES_LOAD_FAULT) && offload_lookup);
        unsigned calls=gate_calls;
        CHECK(gpon_aes_arm_switch(110)==-EAGAIN && writes==before && gate_calls==calls);
        gate_error=0;CHECK(!gpon_aes_stage_key(onu.aes_key));
        CHECK(!luna_aes_faults && !offload_lookup);

        reset();CHECK(request()==6);offload_lookup=true;gate_error=errors[i];before=writes;
        CHECK(gpon_aes_arm_switch(110)==errors[i] && writes==before);
        CHECK(luna_aes_parked && (luna_aes_faults&LUNA_AES_ARM_FAULT));
        CHECK(!luna_gpon_data_ready());
        /* A valid old park must not clear an unresolved gate fault. */
        CHECK(gpon_aes_cancel_switch()==errors[i] && writes==before);
        CHECK((luna_aes_faults&LUNA_AES_CANCEL_FAULT) && !luna_gpon_data_ready());
        gate_error=0;CHECK(!gpon_aes_cancel_switch());
        CHECK(!gpon_aes_arm_switch(110));
        CHECK(!luna_aes_faults && !offload_lookup);
        offload_lookup=true;gate_error=errors[i];before=writes;
        CHECK(gpon_aes_cancel_switch()==errors[i] && writes==before);
        CHECK(!luna_aes_parked && (regs[0x3014/4]&0x3fffffff)==110);
        CHECK((luna_aes_faults&LUNA_AES_CANCEL_FAULT) && offload_lookup);
        gate_error=0;CHECK(!gpon_aes_cancel_switch() && !offload_lookup);
    }
    /* A past-to-past refresh must not keep withdrawing the accelerator
     * throughout the OLT negotiation window. */
    reset();CHECK(request()==6);offload_lookup=true;
    unsigned calls=gate_calls;
    for(unsigned poll=0;poll<20;poll++) {
        CHECK(!gpon_ploam_poll_keys(&onu));
        CHECK(gate_calls==calls && offload_lookup && luna_gpon_data_ready());
    }
    /* Retain the old comparator when the future time expires at closure. */
    reset();CHECK(request()==6);unsigned before=writes;
    u32 parked=regs[0x3014/4];gate_frame_advance=11;
    CHECK(gpon_aes_arm_switch(110)==-ETIME && writes==before);
    CHECK(regs[0x3014/4]==parked && luna_aes_parked && !luna_aes_faults);
    calls=gate_calls;
    for(unsigned retry=0;retry<3;retry++)
        CHECK(gpon_aes_arm_switch(110)==-ETIME && gate_calls==calls && writes==before);
    reset();before=writes;
    CHECK(gpon_aes_stage_key(onu.aes_key)==-EAGAIN);
    CHECK(!gate_calls && writes==before && offload_lookup);
    /* The real common key reset re-establishes its parking sentinel before
     * starting a new round, even if a previous schedule was retained. */
    onu.aes_switch_time=110;CHECK(request()==6);
    CHECK(onu.aes_switch_time==0xffffffffu && onu.key_staged);
}

int main(void)
{
    independent_gate();
    register_observation(); generations(); deferred();
#ifdef HG1_AES_REJECTED_FIRST
    rejected_schedule(); final_completion_sample();
#else
    final_completion_sample(); rejected_schedule();
#endif
    failures(); lifetime();
    puts("AES key lifecycle: PASS; assertions / scenarios:");
    number(checks); number(cases);
    return 0;
}
