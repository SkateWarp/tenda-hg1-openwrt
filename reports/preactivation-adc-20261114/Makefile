ROOT := $(abspath ../..)
PORT := $(ROOT)/overlay/package/utils/gpon-provision/src
OUT ?= /tmp/hg1-adc-owner-check
MIPS_CC ?= mips-openwrt-linux-musl-gcc
COMMON := -std=gnu11 -O1 -g -ffunction-sections -fdata-sections -Wl,--gc-sections -I. -I$(PORT) -I$(OUT)
SOURCES := adc-owner-test.c $(PORT)/hg1_optics_sequence.c $(PORT)/hg1_optics_io.c

.PHONY: check contract native mips
check: native mips

contract:
	python3 check_contract.py

$(OUT)/hg1/hg1_optics_sequence.h: $(PORT)/hg1_optics_sequence.h
	mkdir -p $(@D)
	cp $< $@

native: contract $(OUT)/hg1/hg1_optics_sequence.h
	$(CC) $(COMMON) -no-pie -fsanitize=address,undefined $(SOURCES) -o $(OUT)/adc-owner-native
	$(OUT)/adc-owner-native

mips: contract $(OUT)/hg1/hg1_optics_sequence.h
	$(MIPS_CC) $(COMMON) -DHG1_RUNTIME_MIPS -static -nostdlib -ffreestanding \
		-fno-builtin -fno-stack-protector -fno-pic -mno-abicalls -G0 -Wl,-e,_start \
		-msoft-float -mips32 -mfix-rlx -mno-branch-likely -fno-schedule-insns2 \
		$(SOURCES) $(ROOT)/overlay/tools/tenda-hg1/mips_test_runtime.c -lgcc -o $(OUT)/adc-owner-mips
	qemu-mips -cpu 4Kc $(OUT)/adc-owner-mips
