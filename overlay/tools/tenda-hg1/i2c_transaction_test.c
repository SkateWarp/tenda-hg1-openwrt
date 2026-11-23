/* SPDX-License-Identifier: GPL-2.0-or-later */
/* Production I2C functions with a timed command-register boundary. */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
typedef uint8_t u8;
typedef uint32_t u32;
#define BIT(n) (1u << (n))
#define SOC_IO_MODE_EN 0x70u
#define IO_I2C_EN_BUS0 pad_base
#define CHECK(x) do { assertions++; assert(x); } while (0)
#include "i2c_registers.inc"

static unsigned assertions, cases, now_us, delayed_us, settled_us;
static unsigned pad_base, pad_value, original_pad, mode_changes;
static unsigned bosa_i2c_bus, bosa_lock, held;
static bool bosa_i2c_restore_pad, hg1_mode;
struct controller {
    u32 cfg, adr, wd, rd, cmd;
    unsigned finish_after, done_at, command_reads, nack_sample;
    unsigned submissions, completed, overlap, transfer_writes, route_errors;
    unsigned program_at, start_at;
    bool active, stuck, current, nack_at_done, sticky_nack;
};
static struct controller controllers[2];
#define lockdep_assert_held(lock) do { (void)(lock); CHECK(held); } while (0)

static void tick(unsigned amount)
{
    now_us += amount;
    for (unsigned b=0; b<2; b++) {
        struct controller *c=&controllers[b];
        if (c->active && !c->stuck && now_us>=c->done_at &&
            (pad_value&BIT(pad_base+b))) {
            c->active=false; c->completed++;
            c->cmd &= ~(I2C_CMD_EN|I2C_CMD_BUSY);
            if (c->nack_at_done) c->cmd |= I2C_CMD_NACK;
        }
    }
}
static int bus_for(u32 reg, u32 base)
{
    if (reg==base) return 0;
    if (reg==base+I2C_BUS_STRIDE) return 1;
    return -1;
}
static u32 sw_rd(u32 reg)
{
    int b;
    CHECK(held);
    if (reg==SOC_IO_MODE_EN) return pad_value;
    if ((b=bus_for(reg,I2C_IND_CMD))>=0) {
        struct controller *c=&controllers[b];
        if (c->active && !(pad_value&BIT(pad_base+b))) c->route_errors++;
        u32 value=c->cmd;
        if (c->current && c->command_reads++==c->nack_sample) value|=I2C_CMD_NACK;
        return value;
    }
    if ((b=bus_for(reg,I2C_CONFIG0))>=0) return controllers[b].cfg;
    if ((b=bus_for(reg,I2C_IND_RD))>=0) {
        CHECK(!controllers[b].active);return controllers[b].rd;
    }
    CHECK(0);return 0;
}
static void sw_wr(u32 reg,u32 value)
{
    int b;CHECK(held);
    if (reg==SOC_IO_MODE_EN) {
        if (value!=pad_value)mode_changes++;
        pad_value=value;
        if (hg1_mode)CHECK(pad_value==0x01024040);
        tick(0);
        return;
    }
    struct controller *c=NULL;
    if ((b=bus_for(reg,I2C_CONFIG0))>=0)c=&controllers[b];
    else if ((b=bus_for(reg,I2C_IND_ADR))>=0)c=&controllers[b];
    else if ((b=bus_for(reg,I2C_IND_WD))>=0)c=&controllers[b];
    else if ((b=bus_for(reg,I2C_IND_CMD))>=0)c=&controllers[b];
    CHECK(c && b>=0);
    if(c->active)c->overlap++;
    if(!c->transfer_writes)c->program_at=now_us;
    c->transfer_writes++;
    if(reg==I2C_CONFIG0+b*I2C_BUS_STRIDE)c->cfg=value;
    else if(reg==I2C_IND_ADR+b*I2C_BUS_STRIDE)c->adr=value;
    else if(reg==I2C_IND_WD+b*I2C_BUS_STRIDE)c->wd=value;
    else {
        CHECK(value&I2C_CMD_EN);
        u32 old_nack=c->sticky_nack?(c->cmd&I2C_CMD_NACK):0;
        c->cmd=value|I2C_CMD_BUSY|old_nack;c->current=true;
        c->active=true;c->submissions++;c->start_at=now_us;
        c->command_reads=0;c->done_at=now_us+c->finish_after;
        tick(0);
    }
}
static void sw_field(u32 reg,unsigned hi,unsigned lo,u32 value)
{
    CHECK(lo<=hi && hi<32);
    u32 mask=(~0u>>(31-hi))&(~0u<<lo);
    sw_wr(reg,(sw_rd(reg)&~mask)|((value<<lo)&mask));
}
static void usleep_range(unsigned low,unsigned high)
{
    CHECK(high==low+100);settled_us+=low;tick(low);
}
static void udelay(unsigned delay)
{
    CHECK(delay==10);delayed_us+=delay;tick(delay);
}
#include "i2c_driver.inc"

/* Earlier driver inputs have no separate timing argument. */
static int wait_done(u32 command, u32 *status)
{
#ifdef HG1_TEST_DDMI_TIMING
    return i2c_wait_done(command, status, I2C_XACT_SETTLE_US);
#else
    return i2c_wait_done(command, status);
#endif
}

static void reset(unsigned bus,bool restore)
{
    memset(controllers,0,sizeof(controllers));
    for(unsigned b=0;b<2;b++) {
        controllers[b].cfg=0xa5a55a5a;
        controllers[b].rd=0xa5a5007b;
        controllers[b].nack_sample=~0u;
    }
    now_us=delayed_us=settled_us=mode_changes=0;
    held=1;pad_base=13;bosa_i2c_bus=bus;bosa_i2c_restore_pad=restore;
    hg1_mode=false;pad_value=original_pad=0x01020040;
    cases++;
}
static void arm(struct controller *c,unsigned duration)
{
    c->cmd=I2C_CMD_EN|I2C_CMD_BUSY;c->active=true;
    c->done_at=now_us+duration;c->current=true;tick(0);
}
static int transfer(unsigned kind,u32 *last)
{
    if(kind==0)return bosa_i2c_read8(0x54,0x27);
    if(kind==1)return bosa_i2c_write_raw(0x54,0x27,0xa6);
    return i2c_rd_bus(bosa_i2c_bus,0x54,0x27,last);
}
static void final_window(void)
{
    const unsigned finish[]={0,1,599,600,601,609,610,10590,10591,10599,10600};
    for(unsigned bus=0;bus<2;bus++)for(unsigned n=0;n<sizeof(finish)/sizeof(finish[0]);n++) {
        reset(bus,false);pad_value|=BIT(pad_base+bus);
        struct controller *c=&controllers[bus];u32 last=~0u;
        arm(c,finish[n]);
        CHECK(!wait_done(I2C_IND_CMD+bus*I2C_BUS_STRIDE,&last));
        CHECK(!(last&(I2C_CMD_EN|I2C_CMD_BUSY)) && !c->active);
        CHECK(delayed_us<=10000 && settled_us==600 && c->completed==1);
    }
    for(unsigned bus=0;bus<2;bus++) {
        reset(bus,false);pad_value|=BIT(pad_base+bus);
        struct controller *c=&controllers[bus];u32 last=0;
        arm(c,10601);CHECK(wait_done(I2C_IND_CMD+bus*I2C_BUS_STRIDE,&last)==-ETIMEDOUT);
        CHECK(c->active && delayed_us==10000 && settled_us==600);
        CHECK(last&(I2C_CMD_EN|I2C_CMD_BUSY));
    }
}
static void pending_fence(void)
{
    for(unsigned bus=0;bus<2;bus++)for(unsigned restore=0;restore<2;restore++)for(unsigned kind=0;kind<3;kind++) {
        reset(bus,restore);struct controller *c=&controllers[bus];u32 last=0;
        arm(c,100);c->current=false;c->finish_after=10;
        int ret=transfer(kind,&last);
        CHECK(ret==(kind==1?0:0x7b));
        CHECK(!c->overlap && c->submissions==1 && c->completed==2);
        CHECK(c->program_at>=100 && c->start_at>=100 && !c->route_errors);
        if(kind!=2)CHECK(!!(pad_value&BIT(pad_base+bus))==!restore);
    }
    for(unsigned bus=0;bus<2;bus++)for(unsigned restore=0;restore<2;restore++)for(unsigned kind=0;kind<3;kind++)for(unsigned bits=1;bits<=3;bits++) {
        reset(bus,restore);struct controller *c=&controllers[bus];u32 last=0;
        arm(c,1);c->stuck=true;c->current=false;
        c->cmd=(bits&1?I2C_CMD_EN:0)|(bits&2?I2C_CMD_BUSY:0);
        CHECK(transfer(kind,&last)==-EBUSY);
        CHECK(!c->overlap && !c->submissions && !c->transfer_writes);
        CHECK(delayed_us==10000 && !settled_us && !c->route_errors);
        if(kind!=2)CHECK(!!(pad_value&BIT(pad_base+bus))==!restore);
    }
}
static void predecessor_boundaries(void)
{
    const unsigned finish[]={1,9990,9991,9999,10000,10001};
    for(unsigned bus=0;bus<2;bus++)for(unsigned kind=0;kind<3;kind++)for(unsigned i=0;i<sizeof(finish)/sizeof(finish[0]);i++) {
        reset(bus,true);struct controller *c=&controllers[bus];u32 last=0;
        arm(c,finish[i]);c->current=false;
        int ret=transfer(kind,&last);
        if(finish[i]>10000) {
            CHECK(ret==-EBUSY && !c->transfer_writes && c->active);
            CHECK(delayed_us==10000 && !settled_us);
        } else {
            CHECK(ret==(kind==1?0:0x7b));
            CHECK(c->program_at>=finish[i] && c->completed==2 && c->submissions==1);
            CHECK(delayed_us<=10000 && settled_us==600);
        }
        CHECK(!c->overlap && !c->route_errors);
    }
    /* A genuinely timed-out write is not resubmitted. A later independent
     * operation first waits for that old hardware command to finish. */
    for(unsigned bus=0;bus<2;bus++)for(unsigned kind=0;kind<3;kind++) {
        reset(bus,true);struct controller *c=&controllers[bus];u32 last=0;
        c->stuck=true;
        CHECK(bosa_i2c_write_raw(0x54,0x27,0xa6)==-ETIMEDOUT);
        CHECK(c->active && c->submissions==1 && !c->overlap);
        unsigned resume=now_us+50;
        c->stuck=false;c->done_at=resume;c->finish_after=0;
        CHECK(transfer(kind,&last)==(kind==1?0:0x7b));
        CHECK(c->submissions==2 && c->completed==2 && !c->overlap && c->start_at>=resume);
    }
}
static void transactions(void)
{
    for(unsigned bus=0;bus<2;bus++)for(unsigned restore=0;restore<2;restore++)for(unsigned kind=0;kind<3;kind++)for(unsigned late=0;late<2;late++) {
        reset(bus,restore);struct controller *c=&controllers[bus];u32 last=~0u;
        c->finish_after=late?10600:0;
        CHECK(transfer(kind,&last)==(kind==1?0:0x7b));
        CHECK(c->submissions==1 && c->completed==1 && !c->overlap);
        CHECK(c->adr==0x27 && c->cfg==0xa5b50270);
        CHECK((c->cmd&I2C_CMD_RW_WR)==(kind==1?I2C_CMD_RW_WR:0));
        if(kind==1)CHECK(c->wd==0xa6);
        if(kind==2)CHECK(!(last&(I2C_CMD_EN|I2C_CMD_BUSY)));
    }
    for(unsigned bus=0;bus<2;bus++)for(unsigned kind=0;kind<3;kind++) {
        reset(bus,true);struct controller *c=&controllers[bus];u32 last=0;
        c->finish_after=10601;
        CHECK(transfer(kind,&last)==-ETIMEDOUT);
        CHECK(c->active && c->submissions==1 && !c->overlap);
        CHECK(delayed_us==10000 && settled_us==600);
        if(kind!=2)CHECK(!(pad_value&BIT(pad_base+bus)));
    }
}
static void nack_history(void)
{
    for(unsigned bus=0;bus<2;bus++)for(unsigned sample=0;sample<=1000;sample++) {
        reset(bus,false);pad_value|=BIT(pad_base+bus);
        struct controller *c=&controllers[bus];u32 last=~0u;
        arm(c,10600);c->nack_sample=sample;
        CHECK(wait_done(I2C_IND_CMD+bus*I2C_BUS_STRIDE,&last)==-EIO);
        CHECK(!c->active && c->completed==1 && delayed_us==10000);
        CHECK(last==(sample==1000?I2C_CMD_NACK:0));
    }
    for(unsigned bus=0;bus<2;bus++)for(unsigned sticky=0;sticky<2;sticky++)for(unsigned kind=0;kind<3;kind++) {
        reset(bus,true);struct controller *c=&controllers[bus];u32 last=0;
        c->cmd=I2C_CMD_NACK;c->sticky_nack=sticky;
        CHECK(transfer(kind,&last)==(sticky?-EIO:(kind==1?0:0x7b)));
        CHECK(c->submissions==1 && !c->overlap);
    }
}
static void routing_and_independence(void)
{
    for(unsigned bus=0;bus<2;bus++)for(unsigned kind=0;kind<3;kind++) {
        reset(bus,false);struct controller *other=&controllers[!bus];u32 last=0;
        arm(other,1);other->stuck=true;other->current=false;
        CHECK(transfer(kind,&last)==(kind==1?0:0x7b));
        CHECK(other->active && !other->transfer_writes && !other->submissions);
        CHECK((pad_value&~BIT(pad_base+bus))==original_pad);
    }
    for(unsigned kind=0;kind<3;kind++)for(unsigned state=0;state<4;state++) {
        reset(1,false);pad_value=original_pad=0x01024040;hg1_mode=true;u32 last=0;
        struct controller *c=&controllers[1];
        if(state==1) {arm(c,100);c->current=false;}
        if(state==2) {arm(c,100);c->current=false;c->stuck=true;}
        if(state==3)c->finish_after=10601;
        CHECK(transfer(kind,&last)==(state==2?-EBUSY:state==3?-ETIMEDOUT:(kind==1?0:0x7b)));
        CHECK(!mode_changes && pad_value==original_pad);
    }
}
#ifdef HG1_TEST_DDMI_TIMING
static int temperature_read(unsigned int khz)
{
#if defined(HG1_TEST_DDMI_OVER_1MHZ)
    return bosa_i2c_read_hg1_page3(0x302, khz);
#elif defined(HG1_TEST_DDMI_RATES)
    return bosa_i2c_read_hg1_temperature(0x302, khz);
#else
    CHECK(khz == 100);
    return bosa_i2c_read_hg1_temperature(0x302);
#endif
}

static void hg1_temperature_timing(void)
{
    const struct {
        unsigned int khz, divider, settle_us;
    } profiles[] = {
        { 100, 312, 350 },
#ifdef HG1_TEST_DDMI_RATES
        { 400, 78, 100 },
        { 1000, 31, 50 },
#endif
#ifdef HG1_TEST_DDMI_OVER_1MHZ
        { 1008, 30, 50 },
        { 1116, 27, 50 },
        { 1250, 24, 50 },
#endif
    };
    const int expect[] = {0x7b, -EIO, 0x7b, -ETIMEDOUT};

    for (unsigned n = 0; n < sizeof(profiles) / sizeof(profiles[0]); n++) {
        const unsigned settle = profiles[n].settle_us;
        const unsigned durations[] = {settle + 10, settle + 10, settle + 10000, settle + 10001};

        for (unsigned i = 0; i < sizeof(durations) / sizeof(durations[0]); i++) {
            reset(1, false);
            pad_value = original_pad = 0x01024040;
            hg1_mode = true;
            struct controller *c = &controllers[1];

            c->finish_after = durations[i];
            if (i == 1)
                c->nack_sample = 0;
            CHECK(temperature_read(profiles[n].khz) == expect[i]);
            CHECK((c->cfg & 0x3ff) == profiles[n].divider);
            CHECK(((c->cfg >> I2C_CFG_DEV_ID_LSB) & 0x7f) == 0x55);
            CHECK(c->adr == 2 && c->submissions == 1 && !c->overlap && !mode_changes);
            CHECK(settled_us == settle && delayed_us <= 10000);
            if (i == 3) {
                CHECK(c->active && bosa_i2c_read8(0x55, 3) == 0x7b);
                CHECK(c->submissions == 2 && c->start_at >= durations[i] && !c->overlap);
                CHECK((c->cfg & 0x3ff) == I2C_CLKDIV_50K);
            }
        }
    }
#ifdef HG1_TEST_DDMI_RATES
    reset(1, false);
    CHECK(temperature_read(200) == -EINVAL);
    CHECK(!controllers[1].transfer_writes && !controllers[1].submissions);
#endif
}
#endif
static void number(unsigned n)
{
    char text[16];unsigned i=sizeof(text)-1;text[i]=0;
    do {text[--i]='0'+n%10;n/=10;} while(n);
    puts(text+i);
}
int main(void)
{
#ifdef HG1_I2C_PENDING_FIRST
    pending_fence();final_window();
#else
    final_window();pending_fence();
#endif
    predecessor_boundaries();transactions();nack_history();routing_and_independence();
#ifdef HG1_TEST_DDMI_TIMING
    hg1_temperature_timing();
#endif
    puts("I2C production transactions: PASS; assertions / scenarios:");
    number(assertions);number(cases);return 0;
}
