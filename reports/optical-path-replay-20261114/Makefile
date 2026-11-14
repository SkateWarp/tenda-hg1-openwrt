ROOT := $(abspath ../../)
PORT := $(ROOT)/overlay/package/utils/gpon-provision/src
OUT ?= /tmp/hg1-optical-path-replay
SOURCES := $(PORT)/hg1_optics_sequence.c $(PORT)/hg1_optics_io.c $(PORT)/hg1_optics.c

.PHONY: modern
modern: $(OUT)/compare-modern

$(OUT)/compare-modern: compare_modern.c $(SOURCES) $(wildcard $(PORT)/*.h)
	mkdir -p $(OUT)
	$(CC) -std=gnu11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined \
		-fno-omit-frame-pointer -no-pie -I$(PORT) compare_modern.c $(SOURCES) -o $@
