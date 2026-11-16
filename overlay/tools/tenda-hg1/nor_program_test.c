/* SPDX-License-Identifier: GPL-2.0-only
 * Actual checked core and MTD writer; independent in-memory JEDEC model.
 * No physical MMIO, factory bytes, filesystem writes or target credentials.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
#include "hg1_nor_core.h"

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int64_t s64;
typedef int64_t loff_t;
typedef unsigned char u_char;
#define __iomem
#define BIT(n) (1u << (n))
#define IS_ALIGNED(x,a) (((x)&((a)-1))==0)
#define NSEC_PER_MSEC 1000000ULL
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define REQUIRE(c) do { if (!(c)) return __LINE__; } while (0)
struct device { unsigned unused; };
struct mutex { unsigned held; };
struct mtd_info { void *priv; u64 size; u32 erasesize; struct { struct device *parent; } dev; };
struct erase_info { u64 addr,len,fail_addr; };
static unsigned lock_errors, mapped_reads, log_lines;
static u64 now,busy_sleep_step;
static void mutex_lock(struct mutex *m) { if (m->held) lock_errors++; m->held=1; }
static void mutex_unlock(struct mutex *m) { if (!m->held) lock_errors++; m->held=0; }
static u64 ktime_get_ns(void) { now += 1000; return now; }
static void usleep_range(unsigned low, unsigned high) { now += busy_sleep_step; }
static void memcpy_fromio(void *d, const void *s, size_t n) { mapped_reads++; memcpy(d,s,n); }
#define dev_err(...) do { log_lines++; } while (0)
#define dev_err_ratelimited(...) do { log_lines++; } while (0)
static void cond_resched(void) {}
struct luna_nor;
static int nor_cmd_xfer(struct luna_nor *n, u8 op, s64 addr, unsigned dummy,
                        const u8 *out, u8 *in, size_t size);
static int nor_cmd(struct luna_nor *n, u8 op, int64_t addr, const u8 *out, u8 *in, size_t len) { return -EOPNOTSUPP; }
static int wait_idle(struct luna_nor *n, unsigned delay) { return -EOPNOTSUPP; }
static int wait_idle_atomic(struct luna_nor *n, unsigned delay) { return -EOPNOTSUPP; }
#include "nor_program_adapter.h"

#define BASE HG1_NOR_BOOT_END
static u8 flash[HG1_NOR_SIZE], input[513];
static struct luna_nor adapter;
static struct device device;
enum fault_mode { NONE, BEFORE_READ, PP_PREFIX, POST_PP_WEL, PIO_GLITCH, ARRAY_BIT, TRANSPORT,
    SECOND_PP_PREFIX, PP_REFUSED, SLEEP_PAUSE, IRQ_PAUSE, STUCK_BUSY, PP_ARM_PAUSE, ERASE_SECOND_BUSY, READ_AFTER_BUSY };
static struct chip {
    unsigned calls, programs, erases, wrens, bytes, failure, busy_polls, pause_done;
    unsigned inherited_reads,damage_after_write,post_program_reads;
    u8 status;
} chip;

static int transfer(void *context, u8 op, unsigned addresses, unsigned dummy,
                    u32 offset, const u8 *out, u8 *in, size_t size)
{
    struct chip *c=context;
    c->calls++;
    if (dummy || (addresses != (op==0x03 || op==0x02 || op==0x20 ? 3u : 0u))) return -1;
    switch (op) {
    case 0x05:
        if (size!=1 || !in) return -1;
        if (c->failure==READ_AFTER_BUSY && c->programs && ++c->post_program_reads>=2)
            c->status=1;
        *in=c->status;
        if ((*in&1) && c->inherited_reads) {c->inherited_reads--;c->status=0;}
        if ((*in&1) && (c->failure==SLEEP_PAUSE || c->failure==IRQ_PAUSE) &&
            (c->programs || c->erases) && !c->busy_polls++)
            c->status=0; /* flash completes autonomously while the task sleeps */
        return 0;
    case 0x35:
        if (size!=1 || !in) return -1;
        *in=0;
        return 0;
    case 0x06:
        c->wrens++; c->status=2;
        return size ? -1 : 0;
    case 0x03:
        if (!in || out || offset>sizeof(flash) || size>sizeof(flash)-offset) return -1;
        if (c->failure==BEFORE_READ) return -1;
        memcpy(in,flash+offset,size);
        if (c->failure==PIO_GLITCH && c->programs && size) in[size-1]^=1;
        return 0;
    case 0x02: {
        size_t bytes=size;
        if (!out || in || c->status!=2 || !size || size>256-(offset&255)) return -1;
        if (c->failure==PP_REFUSED) return -1;
        c->programs++;
        bool partial=c->failure==PP_PREFIX || c->failure==TRANSPORT ||
            (c->failure==SECOND_PP_PREFIX && c->programs==2);
        if (partial) bytes=size>13 ? 13 : 1;
        for (size_t n=0;n<bytes;n++) flash[offset+n]&=out[n];
        c->bytes+=bytes;
        c->status=c->failure==POST_PP_WEL ? 2 :
            (c->failure==SLEEP_PAUSE || c->failure==IRQ_PAUSE ||
             c->failure==STUCK_BUSY || c->failure==PP_ARM_PAUSE) ? 1 : 0;
        c->busy_polls=0;
        c->post_program_reads=0;
        if ((c->failure==ARRAY_BIT || c->damage_after_write) && bytes) flash[offset+bytes-1]^=1;
        if (c->failure==TRANSPORT) adapter.transport_fault=true;
        return partial ? -1 : 0;
    }
    case 0x20:
        if (out || in || size || c->status!=2 || (offset&4095) || offset>sizeof(flash)-4096) return -1;
        c->erases++;memset(flash+offset,0xff,4096);c->busy_polls=0;
        c->status=(c->failure==SLEEP_PAUSE || c->failure==IRQ_PAUSE ||
            (c->failure==ERASE_SECOND_BUSY && c->erases==2)) ? 1 : 0;
        if (c->damage_after_write) flash[offset+4095]=0;
        return 0;
    default: return -1;
    }
}

/* Independent command-level chip, with the real hg1_transfer deadline body.
 * The PIO fixture separately exercises actual IRQ/sample timestamp placement. */
static int nor_cmd_xfer(struct luna_nor *n, u8 op, s64 addr, unsigned dummy,
                        const u8 *out, u8 *in, size_t size)
{
    if (n->transport_fault) return -EIO;
    int ret=transfer(&chip,op,addr>=0 ? 3 : 0,dummy,addr>=0 ? (u32)addr : 0,out,in,size);
    n->transaction_sample_ns=op==OP_RDSR ? ktime_get_ns() : 0;
    n->transaction_end_ns=ktime_get_ns();
    if (!ret && !chip.pause_done &&
        ((chip.failure==IRQ_PAUSE && op==OP_RDSR && (chip.programs || chip.erases) && in && (*in&1)) ||
         (chip.failure==PP_ARM_PAUSE && op==OP_PP))) {
        chip.pause_done=1;
        now+=200000000ULL;
    }
    return ret;
}

static void reset(enum fault_mode mode)
{
    memset(&adapter,0,sizeof(adapter)); memset(&chip,0,sizeof(chip));
    memset(flash,0xff,sizeof(flash)); memset(input,0x5a,sizeof(input));
    lock_errors=mapped_reads=log_lines=0; now=0; chip.failure=mode;
    busy_sleep_step=mode==SLEEP_PAUSE ? 200000000ULL :
        (mode==STUCK_BUSY || mode==READ_AFTER_BUSY) ? 50000000ULL :
        mode==ERASE_SECOND_BUSY ? 1000000000ULL : 0;
    adapter.hg1=true; adapter.window=flash; adapter.mtd.priv=&adapter;
    adapter.mtd.size=sizeof(flash); adapter.mtd.erasesize=4096;adapter.mtd.dev.parent=&device;
    adapter.checked=(struct hg1_nor){.bus={hg1_transfer,&adapter},.write_begin=BASE,
        .write_end=BASE+0x3000,.poll_budget=64,.profile=HG1_NOR_BY25Q64ES,.ready=1};
}

static int checks(void)
{
    size_t count;
    reset(NONE); count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE+0xb0,28,&count,input)==0);
    REQUIRE(count==28 && chip.programs==1 && !memcmp(flash+BASE+0xb0,input,28));
    REQUIRE(!adapter.program_fault.valid && !lock_errors && !mapped_reads);
    count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE+0xb0,28,&count,input)==0);
    REQUIRE(count==28 && chip.programs==1 && chip.wrens==1);
    /* JFFS2 can clear the accurate bit in an existing node header. */
    input[2]&=~8u; count=0;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE+0xb0,12,&count,input)==0);
    REQUIRE(count==12 && chip.programs==2 && flash[BASE+0xb2]==input[2]);

    reset(BEFORE_READ); count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE+0xb0,28,&count,input)==-EIO);
    REQUIRE(!count && !chip.programs && !adapter.checked.ready);
    REQUIRE(adapter.program_fault.core.phase==HG1_NOR_PROGRAM_READ_BEFORE);
    REQUIRE(!adapter.program_fault.core.possible_mutation);

    reset(NONE); flash[BASE+0xb0]=0; count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE+0xb0,28,&count,input)==-EIO);
    REQUIRE(!count && !chip.wrens && adapter.checked.ready);
    REQUIRE(adapter.program_fault.core.error==HG1_NOR_NEEDS_ERASE);
    REQUIRE(!adapter.program_fault.core.possible_mutation);

    for (unsigned mode=PP_PREFIX;mode<=TRANSPORT;mode++) {
        reset((enum fault_mode)mode); count=99;
        u32 cursor=BASE+0xb0;
        REQUIRE(luna_nor_write(&adapter.mtd,cursor,28,&count,input)==-EIO);
        REQUIRE(count==28 && chip.programs==1 && !adapter.checked.ready);
        REQUIRE(adapter.program_fault.valid && adapter.program_fault.core.possible_mutation);
        /* Exact caller decision in JFFS2: a failed attempted extent with
         * nonzero retlen becomes obsolete, so it cannot be reused. */
        if (count) cursor+=28;
        REQUIRE(cursor==BASE+0xcc);
        unsigned calls=chip.calls;
        struct luna_nor_program_fault saved; memcpy(&saved,&adapter.program_fault,sizeof(saved));
        count=99;
        REQUIRE(luna_nor_write(&adapter.mtd,cursor,28,&count,input)==-EIO);
        REQUIRE(!count && chip.calls==calls && chip.programs==1);
        REQUIRE(!memcmp(&saved,&adapter.program_fault,sizeof(saved)));
        REQUIRE(!lock_errors);
        if (mode==PIO_GLITCH) {
            REQUIRE(saved.aperture_checked && !saved.mismatches);
            REQUIRE(!memcmp(flash+BASE+0xb0,input,28));
        }
        if (mode==PP_PREFIX) REQUIRE(!saved.aperture_checked && saved.wip_possible && saved.core.phase==HG1_NOR_PROGRAM_TRANSFER);
        if (mode==POST_PP_WEL) REQUIRE(!saved.aperture_checked && saved.wip_possible && saved.core.phase==HG1_NOR_PROGRAM_WAIT);
        if (mode==PIO_GLITCH || mode==ARRAY_BIT) REQUIRE(saved.core.phase==HG1_NOR_PROGRAM_COMPARE);
        if (mode==TRANSPORT) REQUIRE(!saved.aperture_checked && !mapped_reads);
    }
    reset(SECOND_PP_PREFIX); count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE,300,&count,input)==-EIO);
    REQUIRE(count==300 && chip.programs==2 && chip.bytes==269);
    REQUIRE(adapter.program_fault.offset==BASE+256 && adapter.program_fault.length==44);
    REQUIRE(adapter.program_fault.core.possible_mutation && !adapter.checked.ready);
    REQUIRE(!memcmp(flash+BASE,input,256) && !memcmp(flash+BASE+256,input+256,13));
    REQUIRE(flash[BASE+269]==0xff && !adapter.program_fault.aperture_checked);
    reset(PP_REFUSED); count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE+0xb0,28,&count,input)==-EIO);
    REQUIRE(count==28 && chip.wrens==1 && !chip.programs && !chip.bytes);
    REQUIRE(adapter.program_fault.core.possible_mutation && !adapter.program_fault.aperture_checked);
    for (unsigned mode=SLEEP_PAUSE;mode<=IRQ_PAUSE;mode++) {
        reset((enum fault_mode)mode); count=99;
        REQUIRE(luna_nor_write(&adapter.mtd,BASE+0xb0,28,&count,input)==0);
        REQUIRE(count==28 && now>100000000ULL && !memcmp(flash+BASE+0xb0,input,28));
        REQUIRE(adapter.checked.ready && !adapter.program_fault.valid && !adapter.transfer_error);
        REQUIRE(adapter.status1_valid && !(adapter.status1&1));
    }
    reset(SLEEP_PAUSE); count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE,300,&count,input)==0);
    REQUIRE(count==300 && chip.programs==2 && !memcmp(flash+BASE,input,300));
    REQUIRE(!adapter.program_fault.valid && adapter.checked.ready);
    reset(SLEEP_PAUSE);chip.damage_after_write=1;count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE,28,&count,input)==-EIO);
    REQUIRE(count==28 && now>100000000ULL && adapter.program_fault.core.error==HG1_NOR_READBACK);
    REQUIRE(adapter.program_fault.aperture_checked && adapter.program_fault.mismatches==1);
    reset(SLEEP_PAUSE);chip.status=1;chip.inherited_reads=1;count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE,28,&count,input)==0);
    REQUIRE(count==28 && adapter.checked.ready && !adapter.program_fault.valid);
    reset(STUCK_BUSY);chip.status=1;count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE,28,&count,input)==-EIO);
    REQUIRE(!count && !chip.programs && !chip.wrens && !adapter.checked.ready);
    REQUIRE(adapter.program_fault.core.phase==HG1_NOR_PROGRAM_READ_BEFORE);
    REQUIRE(adapter.program_fault.status1_valid && (adapter.program_fault.status1&1));
    REQUIRE(!adapter.program_fault.aperture_checked);
    reset(READ_AFTER_BUSY);count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE,28,&count,input)==-EIO);
    REQUIRE(count==28 && adapter.program_fault.core.phase==HG1_NOR_PROGRAM_READ_AFTER);
    REQUIRE(adapter.program_fault.status1_valid && (adapter.program_fault.status1&1));
    REQUIRE(adapter.program_fault.wip_possible && !adapter.program_fault.aperture_checked);
    for (unsigned mode=STUCK_BUSY;mode<=PP_ARM_PAUSE;mode++) {
        reset((enum fault_mode)mode); count=99;
        REQUIRE(luna_nor_write(&adapter.mtd,BASE+0xb0,28,&count,input)==-EIO);
        REQUIRE(count==28 && !adapter.checked.ready && chip.programs==1);
        REQUIRE(adapter.program_fault.core.error==HG1_NOR_IO);
        REQUIRE(adapter.program_fault.transfer_phase==LUNA_NOR_TRANSFER_BUSY_DEADLINE);
        REQUIRE(adapter.program_fault.status1_valid && (adapter.program_fault.status1&1));
        REQUIRE(adapter.program_fault.status1_observed_ns>=adapter.program_fault.busy_deadline_ns);
        REQUIRE(!adapter.program_fault.aperture_checked);
    }
    reset(NONE); count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE-1,1,&count,input)==-EINVAL);
    REQUIRE(!count && !chip.calls && !adapter.program_fault.valid);
    struct hg1_nor_program_result result;
    REQUIRE(hg1_nor_program_page_report(&adapter.checked,BASE+0xff,input,2,&result)==HG1_NOR_ALIGNMENT);
    REQUIRE(!result.possible_mutation && result.phase==HG1_NOR_PROGRAM_VALIDATE);
    reset(SLEEP_PAUSE);memset(flash+BASE,0,8192);busy_sleep_step=3100000000ULL;
    struct erase_info erase={.addr=BASE,.len=8192};
    REQUIRE(luna_nor_erase(&adapter.mtd,&erase)==0);
    REQUIRE(chip.erases==2 && adapter.checked.ready && now>6200000000ULL);
    for (unsigned k=0;k<8192;k++) REQUIRE(flash[BASE+k]==0xff);
    reset(ERASE_SECOND_BUSY);memset(flash+BASE,0,8192);
    erase=(struct erase_info){.addr=BASE,.len=8192};
    REQUIRE(luna_nor_erase(&adapter.mtd,&erase)==-EIO);
    REQUIRE(chip.erases==2 && !adapter.checked.ready && erase.fail_addr==BASE+4096);
    REQUIRE(adapter.transfer_phase==LUNA_NOR_TRANSFER_BUSY_DEADLINE);
    reset(SLEEP_PAUSE);memset(flash+BASE,0,4096);busy_sleep_step=3100000000ULL;chip.damage_after_write=1;
    erase=(struct erase_info){.addr=BASE,.len=4096};
    REQUIRE(luna_nor_erase(&adapter.mtd,&erase)==-EIO);
    REQUIRE(chip.erases==1 && !adapter.checked.ready && erase.fail_addr==BASE);
    return 0;
}

int main(void)
{
    int error=checks();
    if (error) {
        char line[16]; unsigned n=sizeof(line)-1; line[n]=0;
        do { line[--n]='0'+error%10; error/=10; } while (error && n);
        puts("NOR program assertion failed at source line:"); puts(line+n); return 1;
    }
    puts("PASS: actual checked NOR/MTD writer, uncertain-program retirement, first-fault preservation, JFFS2 cursor, safe obsolete-header update and injected prefix/WEL/readback/transport faults; simulated JEDEC chip");
    return 0;
}
