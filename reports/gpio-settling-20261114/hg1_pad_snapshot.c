// SPDX-License-Identifier: GPL-2.0-only
/* Read-only native-word observations for the matching HG1 RAM kernel. */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

static void __iomem *gpio, *select, *mode;

static int hg1_pad_show(struct seq_file *s, void *unused)
{
    /* The existing GPON/GPIO drivers use native MIPS words. Explicit raw
     * reads avoid an endian conversion in ioread32be on this kernel. These
     * GPIO data/direction and pad-selection words are not event registers.
     * The reads are sequential, not an atomic snapshot or a voltage probe. */
    u32 mode_before = __raw_readl(mode);
    u32 dir0 = __raw_readl(gpio + 8);
    u32 data0 = __raw_readl(gpio + 12);
    u32 dir1 = __raw_readl(gpio + 0x24);
    u32 data1 = __raw_readl(gpio + 0x28);
    u32 select0 = __raw_readl(select);
    u32 select1 = __raw_readl(select + 4);
    u32 mode_after = __raw_readl(mode);

    seq_printf(s, "mode_before=%08x dir0=%08x data0=%08x dir1=%08x data1=%08x select0=%08x select1=%08x mode_after=%08x\n",
               mode_before, dir0, data0, dir1, data1, select0, select1, mode_after);
    return 0;
}

static int __init hg1_pad_init(void)
{
    if (!of_machine_is_compatible("tenda,hg1"))
        return -ENODEV;
    gpio = ioremap(0x18003300, 0x38);
    select = ioremap(0x1b000048, 8);
    mode = ioremap(0x1b023018, 4);
    if (gpio && select && mode &&
        proc_create_single("hg1_pad_snapshot", 0400, NULL, hg1_pad_show))
        return 0;
    if (mode) iounmap(mode);
    if (select) iounmap(select);
    if (gpio) iounmap(gpio);
    return -ENOMEM;
}

module_init(hg1_pad_init);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Read-only HG1 GPIO and pad selection snapshot");
