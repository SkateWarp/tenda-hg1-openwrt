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
typedef int64_t loff_t;
typedef unsigned char u_char;
#define __iomem
#define NSEC_PER_MSEC 1000000ULL
#define min_t(t, a, b) ((t)(a) < (t)(b) ? (t)(a) : (t)(b))
#define REQUIRE(c) do { if (!(c)) return __LINE__; } while (0)
struct device { unsigned unused; };
struct mutex { unsigned held; };
struct mtd_info { void *priv; u64 size; struct { struct device *parent; } dev; };
static unsigned lock_errors, mapped_reads, log_lines;
static u64 now;
static void mutex_lock(struct mutex *m) { if (m->held) lock_errors++; m->held=1; }
static void mutex_unlock(struct mutex *m) { if (!m->held) lock_errors++; m->held=0; }
static u64 ktime_get_ns(void) { now += 1000; return now; }
static void memcpy_fromio(void *d, const void *s, size_t n) { mapped_reads++; memcpy(d,s,n); }
#define dev_err(...) do { log_lines++; } while (0)
#define dev_err_ratelimited(...) do { log_lines++; } while (0)
static void cond_resched(void) {}
struct luna_nor;
static int nor_cmd(struct luna_nor *n, u8 op, int64_t addr, const u8 *out, u8 *in, size_t len) { return -EOPNOTSUPP; }
static int wait_idle(struct luna_nor *n, unsigned delay) { return -EOPNOTSUPP; }
static int wait_idle_atomic(struct luna_nor *n, unsigned delay) { return -EOPNOTSUPP; }
#include "nor_program_adapter.h"

#define BASE HG1_NOR_BOOT_END
static u8 flash[HG1_NOR_SIZE], input[513];
static struct luna_nor adapter;
static struct device device;
enum fault_mode { NONE, BEFORE_READ, PP_PREFIX, POST_PP_WEL, PIO_GLITCH, ARRAY_BIT, TRANSPORT, SECOND_PP_PREFIX, PP_REFUSED };
static struct chip {
    unsigned calls, programs, wrens, bytes, failure;
    u8 status;
} chip;

static int transfer(void *context, u8 op, unsigned addresses, unsigned dummy,
                    u32 offset, const u8 *out, u8 *in, size_t size)
{
    struct chip *c=context;
    c->calls++;
    if (dummy || (addresses != (op==0x03 || op==0x02 ? 3u : 0u))) return -1;
    switch (op) {
    case 0x05:
        if (size!=1 || !in) return -1;
        *in=c->status;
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
        c->status=c->failure==POST_PP_WEL ? 2 : 0;
        if (c->failure==ARRAY_BIT && bytes) flash[offset+bytes-1]^=1;
        if (c->failure==TRANSPORT) adapter.transport_fault=true;
        return partial ? -1 : 0;
    }
    default: return -1;
    }
}

static void reset(enum fault_mode mode)
{
    memset(&adapter,0,sizeof(adapter)); memset(&chip,0,sizeof(chip));
    memset(flash,0xff,sizeof(flash)); memset(input,0x5a,sizeof(input));
    lock_errors=mapped_reads=log_lines=0; now=0; chip.failure=mode;
    adapter.hg1=true; adapter.window=flash; adapter.mtd.priv=&adapter;
    adapter.mtd.size=sizeof(flash); adapter.mtd.dev.parent=&device;
    adapter.checked=(struct hg1_nor){.bus={transfer,&chip},.write_begin=BASE,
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
        struct luna_nor_program_fault saved=adapter.program_fault;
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
    reset(NONE); count=99;
    REQUIRE(luna_nor_write(&adapter.mtd,BASE-1,1,&count,input)==-EINVAL);
    REQUIRE(!count && !chip.calls && !adapter.program_fault.valid);
    struct hg1_nor_program_result result;
    REQUIRE(hg1_nor_program_page_report(&adapter.checked,BASE+0xff,input,2,&result)==HG1_NOR_ALIGNMENT);
    REQUIRE(!result.possible_mutation && result.phase==HG1_NOR_PROGRAM_VALIDATE);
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
