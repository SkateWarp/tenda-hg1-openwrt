/* SPDX-License-Identifier: GPL-2.0-only
 * Test the actual adapter source with modeled kernel services and MMIO. */
#include "../hg1_gpio_baseline_module.c"

enum { MODE, DIR, DATA, SELECT, USCFG, PROC, GATE, WORDS };
static const unsigned long addresses[] = {
    0x1b023018, 0x18003308, 0x1800330c, 0x1b000048,
    0x1b705014, 0x1b705200, 0x1bf020d8
};
static struct model {
    u32 word[WORDS], written[3];
    unsigned live[WORDS], maps, unmaps, fail_map;
    unsigned reads, data_reads, mode_reads, writes, waits, clocks, irqs;
    unsigned fresh_flip, fresh_other, gate_loss, ignore_low, fail_high13;
    int next_reg, irq, machine;
    u64 now;
    char log[32768];
    size_t used;
} m;
unsigned test_cpus;
static unsigned cases, checks;
#define CHECK(x) do { checks++; if (!(x)) { \
    fprintf(stderr, "case=%u line=%u failed %s\n", cases, __LINE__, #x); exit(1); \
} } while (0)

static unsigned reg_index(const void *p)
{
    unsigned i;
    for (i = 0; i < WORDS; i++) if (p == &m.word[i]) return i;
    CHECK(0); return 0;
}
void *ioremap(unsigned long address, unsigned long size)
{
    unsigned i;
    CHECK(!m.irq && size == 4);
    m.maps++;
    for (i = 0; i < WORDS; i++) if (addresses[i] == address) break;
    CHECK(i < WORDS && !m.live[i]);
    if (m.maps == m.fail_map) return NULL;
    m.live[i] = 1;
    return &m.word[i];
}
void iounmap(void *p)
{
    unsigned i = reg_index(p);
    CHECK(!m.irq && m.live[i]); m.live[i] = 0; m.unmaps++;
}
u32 readl(const void *p)
{
    unsigned i = reg_index(p);
    CHECK(m.irq && m.live[i]);
    if (i == MODE) {
        CHECK(m.next_reg == -1); m.next_reg = 0; m.mode_reads++;
        if (m.gate_loss && m.mode_reads == 3) m.word[GATE] |= 1;
    }
    if (m.next_reg >= 0) {
        CHECK((unsigned)m.next_reg == i);
        if (++m.next_reg == WORDS) m.next_reg = -1;
    } else CHECK(i == DATA);
    if (i == DATA && ++m.data_reads == 3) {
        m.word[DATA] &= ~m.fresh_flip;
        m.word[DATA] ^= m.fresh_other;
    }
    m.reads++; m.now += 100;
    return m.word[i];
}
void writel(u32 value, void *p)
{
    unsigned i = reg_index(p), step = m.writes + (m.fresh_flip ? 1 : 0);
    u32 before = m.word[DATA], expected;
    CHECK(m.irq && m.live[i] && i == DATA && m.writes < 3);
    CHECK(m.next_reg == -1 && step < 3);
    expected = step == 0 ? before & ~1u : before | (step == 1 ? 0x2000u : 1u);
    CHECK(value == expected); /* Fresh RMW and exact LOW0/HIGH13/HIGH0 order. */
    m.written[m.writes++] = value;
    if (m.fail_high13 && step == 1) m.word[DATA] &= ~0x2000u;
    else if (!(m.ignore_low && step == 0)) m.word[DATA] = value;
    m.now += 100;
}
void udelay(unsigned us)
{
    CHECK(m.irq && (us == 10 || us == 90));
    m.waits += us; CHECK(m.waits <= 100); m.now += (u64)us * 1000;
}
u64 ktime_get_mono_fast_ns(void)
{
    CHECK(m.irq); m.clocks++; return m.now++;
}
int of_machine_is_compatible(const char *name)
{
    CHECK(!m.irq && !strcmp(name, "tenda,hg1")); return m.machine;
}
unsigned long test_irq_save(void)
{
    CHECK(!m.irq); m.irq = 1; m.irqs++; return 0;
}
void test_irq_restore(unsigned long flags)
{
    CHECK(m.irq && flags == 0); m.irq = 0;
}
void test_log(const char *format, ...)
{
    va_list ap; int n;
    CHECK(!m.irq && m.used < sizeof(m.log));
    va_start(ap, format);
    n = vsnprintf(m.log + m.used, sizeof(m.log) - m.used, format, ap);
    va_end(ap);
    CHECK(n >= 0 && (size_t)n < sizeof(m.log) - m.used);
    m.used += n;
}
static void reset(void)
{
    memset(&m, 0, sizeof(m)); m.next_reg = -1; m.machine = 1; test_cpus = 1;
    m.word[MODE] = 0x01024040; m.word[DIR] = m.word[SELECT] = 0x2001;
    m.word[DATA] = 0xa5a52001; m.word[USCFG] = 8; m.word[GATE] = 2;
    confirm_stopped = true; cases++;
}
static void run(int expected, unsigned writes, unsigned waits, unsigned maps)
{
    unsigned i;
    CHECK(test_entry() == expected && expected != 0);
    CHECK(!m.irq && m.writes == writes && m.waits == waits && m.maps == maps);
    for (i = 0; i < WORDS; i++) CHECK(!m.live[i]);
    if (maps == WORDS && !m.fail_map) CHECK(m.irqs == 1 && m.clocks == 2);
    if (m.fail_map) CHECK(m.unmaps == m.fail_map - 1 && !m.reads && !m.irqs);
    else CHECK(m.unmaps == maps);
}
int main(void)
{
    unsigned i; struct hg1_gpio_baseline_regs r = { 0 }; unsigned pre = 0, post = 0;
    if (CONFIG_SMP) {
        reset(); run(-EINVAL, 0, 0, 0);
    } else {
        reset(); run(-ECANCELED, 3, 100, 7);
        CHECK((m.word[DATA] & 0x2001) == 0x2001);
        CHECK(strstr(m.log, "helper result=0 main_status=0 cleanup_status=0"));
        reset(); confirm_stopped = false; run(-EPERM, 0, 0, 0);
        reset(); m.machine = 0; run(-ENODEV, 0, 0, 0);
        reset(); test_cpus = 2; run(-EINVAL, 0, 0, 0);
        for (i = 1; i <= 7; i++) { reset(); m.fail_map = i; run(-ENOMEM, 0, 0, i); }
        for (i = 0; i < 3; i++) {
            const u32 data[] = { 0, 1, 0x2000 };
            reset(); m.word[DATA] = data[i]; run(-EIO, 0, 0, 7);
            CHECK(strstr(m.log, "bit0-LOW request attempted: NO"));
        }
        for (i = 0; i < WORDS; i++) if (i != DATA) {
            reset(); m.word[i] ^= i == USCFG ? 8 : 1; run(-EIO, 0, 0, 7);
        }
        reset(); m.ignore_low = 1; run(-EIO, 3, 0, 7);
        CHECK(strstr(m.log, "main_status=-5 cleanup_status=0"));
        for (i = 0; i < 2; i++) {
            const char *line, *end;
            reset(); m.fresh_flip = i ? 0x2000 : 1; run(-EIO, 2, 0, 7);
            CHECK((m.word[DATA] & 0x2001) == 0x2001);
            line = strstr(m.log, "LOW0_REQ      request : valid=0");
            CHECK(line); end = strchr(line, '\n'); CHECK(end);
            CHECK(!strstr(line, "pre_data=") || strstr(line, "pre_data=") > end);
        }
        reset(); m.fresh_other = 0x100; run(-ECANCELED, 3, 100, 7);
        CHECK((m.written[0] & 0x100) && (m.word[DATA] & 0x100));
        reset(); m.gate_loss = 1; run(-EIO, 3, 0, 7);
        CHECK(strstr(m.log, "main_status=-5 cleanup_status=-5"));
        reset(); m.fail_high13 = 1; run(-EIO, 3, 100, 7);
        CHECK(strstr(m.log, "main_status=0 cleanup_status=-5"));
        reset();
        CHECK(hg1_gpio_baseline_cb_request(&r, 13, 0, &pre, &post) == -EINVAL);
        CHECK(hg1_gpio_baseline_cb_request(&r, 1, 1, &pre, &post) == -EINVAL);
        CHECK(hg1_gpio_baseline_cb_request(&r, 0, 2, &pre, &post) == -EINVAL);
        CHECK(hg1_gpio_baseline_cb_delay_us(NULL, 100) == -EINVAL);
        CHECK(!m.maps && !m.reads && !m.writes && !m.waits);
    }
    printf("{\"passed\":true,\"cases\":%u,\"assertions\":%u,\"smp_build\":%u,\"target_ecanceled\":%u,\"actual_adapter_source\":true,\"modeled_hardware\":true}\n", cases, checks, CONFIG_SMP, ECANCELED);
    return 0;
}
