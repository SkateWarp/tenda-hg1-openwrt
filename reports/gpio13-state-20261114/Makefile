# Run the exact diagnostic owner against simulated hardware boundaries.
ROOT := $(abspath ../..)
OUT ?= /tmp/hg1-gpio13-state-tests
CC ?= gcc
MIPS_CC ?= mips-openwrt-linux-musl-gcc
QEMU ?= qemu-mips
IO := $(ROOT)/overlay/package/utils/gpon-provision/src
RUNTIME := $(ROOT)/overlay/tools/tenda-hg1/mips_test_runtime.c
COMMON := -std=gnu11 -g -O1 -ffunction-sections -fdata-sections -Wl,--gc-sections
COMMON += -I. -I$(OUT) -I$(IO)
SOURCES := test_owner.c $(IO)/hg1_optics_sequence.c $(IO)/hg1_optics_io.c
HEADERS := $(wildcard $(IO)/hg1_optics*.h)
DEPS := $(SOURCES) luna_hg1_optics.inc hg1_adc_observe.inc $(IO)/hg1_optics_replay.c $(HEADERS)

.PHONY: check native mips
check: native mips

$(OUT):
	mkdir -p $@

$(OUT)/hg1/hg1_optics_sequence.h: $(IO)/hg1_optics_sequence.h | $(OUT)
	mkdir -p $(@D)
	cp $< $@

$(OUT)/native: $(DEPS) $(OUT)/hg1/hg1_optics_sequence.h Makefile | $(OUT)
	$(CC) $(COMMON) -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie $(SOURCES) -o $@

$(OUT)/mips: $(DEPS) $(OUT)/hg1/hg1_optics_sequence.h $(RUNTIME) Makefile | $(OUT)
	$(MIPS_CC) $(COMMON) -DHG1_RUNTIME_MIPS -static -nostdlib -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -mno-abicalls -G0 -Wl,-e,_start -msoft-float -mips32 -mfix-rlx -mno-branch-likely -fno-schedule-insns2 $(SOURCES) $(RUNTIME) -lgcc -o $@

native: $(OUT)/native
	$(OUT)/native

mips: $(OUT)/mips
	$(QEMU) -cpu 4Kc $(OUT)/mips
