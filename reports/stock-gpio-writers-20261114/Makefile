CC ?= cc
MIPS_CC ?= mips-linux-gcc
QEMU ?= qemu-mips
OUT ?= /tmp/hg1-gpio-writer-tests
CFLAGS := -O2 -Wall -Wextra -Werror

.PHONY: check check-native check-mips
check: check-native check-mips

$(OUT):
	mkdir -p "$@"

$(OUT)/native-%: test_%.c %.c | $(OUT)
	$(CC) $(CFLAGS) -g -fsanitize=address,undefined -fno-omit-frame-pointer "$<" -o "$@"

$(OUT)/mips-%: test_%.c %.c | $(OUT)
	$(MIPS_CC) $(CFLAGS) -static "$<" -o "$@"

check-native: $(OUT)/native-mapper $(OUT)/native-observer
	$(OUT)/native-mapper
	$(OUT)/native-observer

check-mips: $(OUT)/mips-mapper $(OUT)/mips-observer
	$(QEMU) $(OUT)/mips-mapper
	$(QEMU) $(OUT)/mips-observer
