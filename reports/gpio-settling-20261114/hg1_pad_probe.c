// SPDX-License-Identifier: GPL-2.0-only
/* One bounded diagnostic, for the matching RAM kernel only. Not a driver fix. */
#include <linux/bits.h>
#include <linux/delay.h>
#include <linux/io.h>
#include <linux/irqflags.h>
#include <linux/module.h>
#include <linux/of.h>

static bool run;
module_param(run, bool, 0000);

struct pad_sample { u32 mode, direction, data, selection, us, process, gate; };

static void sample(struct pad_sample *s, void __iomem *gpio,
                   void __iomem *selection, void __iomem *mode,
                   void __iomem *us, void __iomem *process, void __iomem *gate)
{
    s->mode = __raw_readl(mode);
    s->direction = __raw_readl(gpio + 8);
    s->data = __raw_readl(gpio + 12);
    s->selection = __raw_readl(selection);
    s->us = __raw_readl(us);
    s->process = __raw_readl(process);
    s->gate = __raw_readl(gate);
}

static bool closed(const struct pad_sample *s)
{
    return (s->direction & (BIT(0) | BIT(13))) == (BIT(0) | BIT(13)) &&
           (s->selection & (BIT(0) | BIT(13))) == (BIT(0) | BIT(13)) &&
           (s->data & BIT(13)) && s->us == BIT(3) &&
           !(s->process & BIT(0)) && !(s->gate & BIT(0));
}

static int __init hg1_pad_probe_init(void)
{
    static const char *const labels[] = {
        "initial", "requested-low", "oem-cleared", "restored-high", "restored-mode"
    };
    struct pad_sample s[5];
    void __iomem *gpio, *selection, *mode, *us, *process, *gate;
    unsigned long flags;
    unsigned i;
    bool restored;
    int result = -EPERM;

    if (!run || !of_machine_is_compatible("tenda,hg1")) return -EPERM;
    gpio = ioremap(0x18003300, 0x10);
    selection = ioremap(0x1b000048, 4);
    mode = ioremap(0x1b023018, 4);
    us = ioremap(0x1b705014, 4);
    process = ioremap(0x1b705200, 4);
    gate = ioremap(0x1bf020d8, 4);
    if (!gpio || !selection || !mode || !us || !process || !gate) {
        result = -ENOMEM;
        goto unmap;
    }

    /* Single-core RAM diagnostic: no concurrent CPU writer during these four
     * register updates. No GPON gate, direction or selection write is made.
     * Hardware inputs may still change; observations are not voltage proof. */
    local_irq_save(flags);
    sample(&s[0], gpio, selection, mode, us, process, gate);
    if (!closed(&s[0]) || !(s[0].data & BIT(0)) || s[0].mode != 0x010a4040) {
        local_irq_restore(flags);
        pr_info("hg1-pad-probe: refused mode=%08x dir=%08x data=%08x select=%08x us=%08x process=%08x gate=%08x\n",
                s[0].mode, s[0].direction, s[0].data, s[0].selection, s[0].us, s[0].process, s[0].gate);
        goto unmap;
    }
    __raw_writel(__raw_readl(gpio + 12) & ~BIT(0), gpio + 12);
    udelay(5);
    sample(&s[1], gpio, selection, mode, us, process, gate);
    __raw_writel(__raw_readl(mode) & ~BIT(19), mode);
    udelay(5);
    sample(&s[2], gpio, selection, mode, us, process, gate);
    /* Always restore both requested fields, even if an observed level or
     * gate differs. No early return is allowed after the first write. */
    __raw_writel(__raw_readl(gpio + 12) | BIT(0), gpio + 12);
    udelay(5);
    sample(&s[3], gpio, selection, mode, us, process, gate);
    __raw_writel((__raw_readl(mode) & ~BIT(19)) | (s[0].mode & BIT(19)), mode);
    udelay(5);
    sample(&s[4], gpio, selection, mode, us, process, gate);
    local_irq_restore(flags);

    restored = closed(&s[4]) && (s[4].data & BIT(0)) &&
               s[4].mode == s[0].mode && s[4].direction == s[0].direction &&
               s[4].selection == s[0].selection;
    for (i = 0; i < ARRAY_SIZE(s); i++)
        pr_info("hg1-pad-probe: %s mode=%08x dir=%08x data=%08x select=%08x us=%08x process=%08x gate=%08x\n",
                labels[i], s[i].mode, s[i].direction, s[i].data, s[i].selection, s[i].us, s[i].process, s[i].gate);
    pr_info("hg1-pad-probe: restored=%u register-writes=4\n", restored);
    result = restored ? 0 : -EIO;
unmap:
    if (gate) iounmap(gate);
    if (process) iounmap(process);
    if (us) iounmap(us);
    if (mode) iounmap(mode);
    if (selection) iounmap(selection);
    if (gpio) iounmap(gpio);
    return result;
}

module_init(hg1_pad_probe_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Bounded HG1 optical pad diagnostic with restoration");
