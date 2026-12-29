CC ?= cc
CFLAGS ?= -O2 -Wall -Wextra -Wpedantic
CPPFLAGS += -D_GNU_SOURCE -I.
BUILD ?= build
CORE = match.c regex.c text.c
SOURCES = main.c walk.c out.c $(CORE)

.PHONY: all test verify
all: $(BUILD)/fq

$(BUILD):
	mkdir -p $@

$(BUILD)/fq: $(SOURCES) fq.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 -pthread $(SOURCES) $(LDFLAGS) -o $@

$(BUILD)/unit: test/unit.c $(CORE) fq.h | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 test/unit.c $(CORE) $(LDFLAGS) -o $@

$(BUILD)/bench: test/bench.c | $(BUILD)
	$(CC) $(CPPFLAGS) $(CFLAGS) -std=c11 test/bench.c $(LDFLAGS) -o $@

test: $(BUILD)/fq $(BUILD)/unit $(BUILD)/bench
	$(BUILD)/unit
	python3 test/integration.py $(BUILD)/fq

verify: $(BUILD)/fq
	python3 verification/replay.py $(BUILD)/fq
