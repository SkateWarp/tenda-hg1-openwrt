// SPDX-License-Identifier: GPL-2.0-only
/* RAM-only, read-only RTL9602C switch ALE capture calibration. */
#include <linux/io.h>
#include <linux/ioport.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/proc_fs.h>
#include <linux/seq_file.h>

#define HG1_CAPTURE_BASE	0x1b028000UL
#define HG1_CAPTURE_SIZE	0x17c
#define CTRL			0x000
#define HSB_LEN			0x040
#define HSB_SPA_LOW		0x0a8
#define HSB_SPA_HIGH		0x0ac
#define HSA_TRANSLATION		0x158
#define HSA_LEN			0x16c
#define HSA_SPA			0x170

static void __iomem *capture;
static struct proc_dir_entry *node;

struct capture_view {
	u32 ctrl, input_len, input_port, result_len, result_port;
	u32 input_pon_index, result_port_mask;
	u32 result_reason, result_l34_translation;
};

static bool observe(struct capture_view *v)
{
	u32 input, input_low, input_high, result;

	v->ctrl = ioread32(capture + CTRL);
	input = ioread32(capture + HSB_LEN);
	v->input_len = input & 0x3fff;
	v->input_pon_index = (input >> 14) & 0x7f;
	input_low = ioread32(capture + HSB_SPA_LOW);
	input_high = ioread32(capture + HSB_SPA_HIGH);
	v->input_port = (input_low >> 31) | ((input_high & 1) << 1);
	v->result_len = ioread32(capture + HSA_LEN) >> 18;
	result = ioread32(capture + HSA_SPA);
	v->result_port = result & 3;
	v->result_port_mask = (result >> 4) & 0xff;
	v->result_reason = (result >> 19) & 0xff;
	v->result_l34_translation = !!(ioread32(capture + HSA_TRANSLATION) & BIT(14));
	return v->ctrl == ioread32(capture + CTRL);
}

static int capture_show(struct seq_file *s, void *unused)
{
	struct capture_view a, b;
	bool first = observe(&a);
	bool second = observe(&b);
	bool stable = first && second && !memcmp(&a, &b, sizeof(a));

	seq_printf(s, "stable=%u valid=%u source=%u command=%u mode=%u",
		   stable, (b.ctrl >> 21) & 1, (b.ctrl >> 1) & 1,
		   b.ctrl & 1, (b.ctrl >> 2) & 7);
	if (stable && (b.ctrl & BIT(21)) && !(b.ctrl & 3)) {
		seq_printf(s, " input_port=%u input_len=%u result_port=%u result_len=%u",
			   b.input_port, b.input_len, b.result_port, b.result_len);
		if (!(b.ctrl & GENMASK(4, 2)))
			seq_printf(s, " input_pon_index=%u result_port_mask=%u"
				   " result_reason=%u result_l34_translation=%u",
				   b.input_pon_index, b.result_port_mask, b.result_reason,
				   b.result_l34_translation);
	}
	seq_putc(s, '\n');
	return 0;
}

static int __init capture_init(void)
{
	if (!of_machine_is_compatible("tenda,hg1"))
		return -ENODEV;
	if (!request_mem_region(HG1_CAPTURE_BASE, HG1_CAPTURE_SIZE, KBUILD_MODNAME))
		return -EBUSY;
	capture = ioremap(HG1_CAPTURE_BASE, HG1_CAPTURE_SIZE);
	if (!capture)
		goto release;
	node = proc_create_single("hg1_ale_observe", 0400, NULL, capture_show);
	if (node)
		return 0;
	iounmap(capture);
release:
	release_mem_region(HG1_CAPTURE_BASE, HG1_CAPTURE_SIZE);
	return -ENOMEM;
}

static void __exit capture_exit(void)
{
	proc_remove(node);
	iounmap(capture);
	release_mem_region(HG1_CAPTURE_BASE, HG1_CAPTURE_SIZE);
}

module_init(capture_init);
module_exit(capture_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Read-only HG1 switch ALE input and forwarding-result observation");
