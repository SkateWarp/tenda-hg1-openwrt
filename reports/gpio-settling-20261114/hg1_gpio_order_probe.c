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

static int __init hg1_gpio_order_probe_init(void)
{
    static const char *const labels[] = {
        "initial", "data-low-first-read", "data-low-after-1us",
        "data-low-after-5us", "data-low-after-100us", "same-direction-first-read",
        "same-direction-after-5us", "same-direction-after-100us", "restored-high"
    };
    struct pad_sample s[2];
    u32 levels[9];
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

    /* Single-core RAM diagnostic. Compare the driver's actual readl/writel
     * accessors and data-before-direction order. The direction write repeats
     * its current value. Delays are nominal; I/O and call overhead also elapse.
     * No GPON gate, pad selection or mode is changed. */
    local_irq_save(flags);
    sample(&s[0], gpio, selection, mode, us, process, gate);
    if (!closed(&s[0]) || !(s[0].data & BIT(0)) || s[0].mode != 0x010a4040) {
        local_irq_restore(flags);
        pr_info("hg1-gpio-order: refused mode=%08x dir=%08x data=%08x select=%08x us=%08x process=%08x gate=%08x\n",
                s[0].mode, s[0].direction, s[0].data, s[0].selection, s[0].us, s[0].process, s[0].gate);
        goto unmap;
    }
    levels[0] = s[0].data;
    writel(readl(gpio + 12) & ~BIT(0), gpio + 12);
    levels[1] = readl(gpio + 12);
    udelay(1);
    levels[2] = readl(gpio + 12);
    udelay(4);
    levels[3] = readl(gpio + 12);
    udelay(95);
    levels[4] = readl(gpio + 12);
    writel(readl(gpio + 8) | BIT(0), gpio + 8);
    levels[5] = readl(gpio + 12);
    udelay(5);
    levels[6] = readl(gpio + 12);
    udelay(95);
    levels[7] = readl(gpio + 12);
    /* Always restore the original high request before returning. */
    writel(readl(gpio + 12) | BIT(0), gpio + 12);
    levels[8] = readl(gpio + 12);
    sample(&s[1], gpio, selection, mode, us, process, gate);
    local_irq_restore(flags);

    restored = closed(&s[1]) && (s[1].data & BIT(0)) &&
               s[1].mode == s[0].mode && s[1].direction == s[0].direction &&
               s[1].selection == s[0].selection;
    for (i = 0; i < ARRAY_SIZE(levels); i++)
        pr_info("hg1-gpio-order: %s data=%08x\n", labels[i], levels[i]);
    pr_info("hg1-gpio-order: restored=%u register-writes=3 mode=%08x dir=%08x select=%08x us=%08x process=%08x gate=%08x\n",
            restored, s[1].mode, s[1].direction, s[1].selection, s[1].us, s[1].process, s[1].gate);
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

module_init(hg1_gpio_order_probe_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Bounded HG1 GPIO access ordering diagnostic with restoration");
