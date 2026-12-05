# Build the C protocol core and the differential checker.
#
# Host build (differential run against the Go corpus):
#   make && ./build/vectorcheck /tmp/vectors.txt
#
# Cross build for the router, from the OpenWrt SDK toolchain:
#   make CC=mipsel-openwrt-linux-musl-gcc LDFLAGS=-static

CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Iinclude
LDFLAGS ?=

SRC := src/crc16.c src/obfuscate.c src/md5.c src/md4.c src/rc4.c \
       src/des.c src/privatetail.c src/mschapv2.c src/gbk.c src/eapol.c \
       src/peap.c
BIN := build/vectorcheck

all: $(BIN)

$(BIN): $(SRC) src/vectorcheck.c include/proto.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(SRC) src/vectorcheck.c $(LDFLAGS)

check: $(BIN)
	./$(BIN) vectors.txt

clean:
	rm -rf build

.PHONY: all check clean
