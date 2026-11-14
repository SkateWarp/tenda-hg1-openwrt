# Run the exact diagnostic owner against simulated hardware boundaries.
ROOT := $(abspath ../..)
OUT ?= /tmp/hg1-gpio13-state-tests
CC ?= gcc
MIPS_CC ?= mips-openwrt-linux-musl-gcc
QEMU ?= qemu-mips
SEQ := $(ROOT)/overlay/target/linux/realtek-luna/files-6.18/drivers/net/ethernet/realtek
IO := $(ROOT)/overlay/package/utils/gpon-provision/src
RUNTIME := $(ROOT)/overlay/tools/tenda-hg1/mips_test_runtime.c
COMMON := -std=gnu11 -g -O1 -ffunction-sections -fdata-sections -Wl,--gc-sections
COMMON += -I. -I$(SEQ) -I$(IO)
SOURCES := test_owner.c $(SEQ)/hg1/hg1_optics_sequence.c $(IO)/hg1_optics_io.c
DEPS := $(SOURCES) luna_hg1_optics.inc hg1_adc_observe.inc $(IO)/hg1_optics_replay.c

.PHONY: check native mips
check: native mips

$(OUT):
	mkdir -p $@

$(OUT)/native: $(DEPS) Makefile | $(OUT)
	$(CC) $(COMMON) -fsanitize=address,undefined -fno-omit-frame-pointer -fno-pie -no-pie $(SOURCES) -o $@

$(OUT)/mips: $(DEPS) $(RUNTIME) Makefile | $(OUT)
	$(MIPS_CC) $(COMMON) -DHG1_RUNTIME_MIPS -static -nostdlib -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -mno-abicalls -G0 -Wl,-e,_start -msoft-float -mips32 -mfix-rlx -mno-branch-likely -fno-schedule-insns2 $(SOURCES) $(RUNTIME) -lgcc -o $@

native: $(OUT)/native
	$(OUT)/native

mips: $(OUT)/mips
	$(QEMU) -cpu 4Kc $(OUT)/mips
