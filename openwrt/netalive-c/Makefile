CC ?= cc
CFLAGS ?= -O2 -std=gnu11 -Wall -Wextra
LDFLAGS ?=
CURL_CFLAGS ?=
CURL_LIBS ?= -lcurl
BUILD_DIR ?= build

SRCS := \
	src/main.c \
	src/config.c \
	src/util.c \
	src/accounting.c \
	src/netdev.c \
	src/statusfile.c \
	src/stats.c \
	src/streamer.c \
	src/pacer.c \
	src/probe.c \
	src/nodes.c \
	src/engine.c

OBJS := $(addprefix $(BUILD_DIR)/,$(SRCS:.c=.o))

all: $(BUILD_DIR)/netalive

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: %.c include/netalive.h | $(BUILD_DIR)
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(CURL_CFLAGS) -Iinclude -c -o $@ $<

$(BUILD_DIR)/netalive: $(OBJS)
	$(CC) $(CFLAGS) -o $@ $(OBJS) $(LDFLAGS) $(CURL_LIBS) -pthread -lm

test: $(BUILD_DIR)/test_core $(BUILD_DIR)/test_stream
	$(BUILD_DIR)/test_core
	$(BUILD_DIR)/test_stream

$(BUILD_DIR)/test_core: tests/test_core.c src/util.c src/config.c \
		src/accounting.c src/pacer.c src/statusfile.c src/stats.c \
		include/netalive.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) -Iinclude -o $@ tests/test_core.c src/util.c \
		src/config.c src/accounting.c src/pacer.c src/statusfile.c \
		src/stats.c -pthread -lm

$(BUILD_DIR)/test_stream: tests/test_stream.c src/util.c src/streamer.c \
		src/pacer.c include/netalive.h | $(BUILD_DIR)
	$(CC) $(CFLAGS) $(CURL_CFLAGS) -Iinclude -o $@ tests/test_stream.c \
		src/util.c src/streamer.c src/pacer.c $(CURL_LIBS) \
		-pthread -lm

clean:
	rm -rf $(BUILD_DIR)

.PHONY: all test clean
