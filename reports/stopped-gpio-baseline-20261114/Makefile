# SPDX-License-Identifier: GPL-2.0-only
#
# External composite module: hg1_gpio_baseline = kernel adapter
# (hg1_gpio_baseline_module.o) + accepted unmodified helper
# (hg1_gpio_baseline_seq.o).
#
# Kernel tree, toolchain and KBUILD_EXTRA_SYMBOLS come from the
# supervisor's invocation, e.g.
#   make KERNELDIR=/path/to/kernel-build CROSS_COMPILE=mips-linux- \
#        KBUILD_EXTRA_SYMBOLS=/path/Module.symvers all
# (command-line overrides propagate to the kernel build), or directly
#   make -C /path/to/kernel-build M=$PWD \
#        KBUILD_EXTRA_SYMBOLS=/path/Module.symvers modules

obj-m := hg1_gpio_baseline.o
hg1_gpio_baseline-y := hg1_gpio_baseline_module.o hg1_gpio_baseline_seq.o

KERNELDIR ?= /lib/modules/$(shell uname -r)/build

.PHONY: all clean

all:
	$(MAKE) -C $(KERNELDIR) M=$(CURDIR) modules

clean:
	$(MAKE) -C $(KERNELDIR) M=$(CURDIR) clean
