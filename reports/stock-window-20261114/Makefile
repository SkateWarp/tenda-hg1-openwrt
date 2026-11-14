CC ?= cc
MIPS_CC ?= mips-linux-gcc
QEMU ?= qemu-mips
OUT ?= /tmp/hg1-window-observer-tests
CFLAGS := -O2 -Wall -Wextra -Werror

.PHONY: check check-native check-mips
check: check-native check-mips

$(OUT):
	mkdir -p "$@"

$(OUT)/native: observer.c test_observer.c | $(OUT)
	$(CC) $(CFLAGS) -g -fsanitize=address,undefined -fno-omit-frame-pointer test_observer.c -o "$@"

$(OUT)/mips: observer.c test_observer.c | $(OUT)
	$(MIPS_CC) $(CFLAGS) -static test_observer.c -o "$@"

check-native: $(OUT)/native
	"$<"

check-mips: $(OUT)/mips
	$(QEMU) "$<"
