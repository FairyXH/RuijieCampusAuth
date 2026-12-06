# Build the C protocol core, the daemon binary and the unit tests.
#
# Host differential run (unchanged contract):
#   make && ./build/vectorcheck vectors.txt
#
# Host daemon build (needs an mbedTLS 3.x tree in $(MBEDTLS_DIR)):
#   make daemon
#
# Cross build for the router (static mipsel):
#   make mipsel MIPS_CC=mipsel-openwrt-linux-musl-gcc \
#       MBEDTLS_DIR=$HOME/work/ruijie/mbedtls-mipsel
#
# Everything the daemon needs is linked statically; the only runtime
# dependency is the libc.

CC      ?= cc
CFLAGS  ?= -O2 -std=c99 -Wall -Wextra -Iinclude \
           -D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE
LDFLAGS ?=
VERSION ?= 0.15.0-c1
COMMIT  ?= $(shell git rev-parse --short HEAD 2>/dev/null || echo dev)
PLATFORM ?= linux/amd64
MBEDTLS_DIR ?= build/deps/mbedtls
MIPS_CC ?= mipsel-openwrt-linux-musl-gcc

CORE_SRC := src/crc16.c src/obfuscate.c src/md5.c src/md4.c src/rc4.c \
            src/des.c src/privatetail.c src/mschapv2.c src/gbk.c src/eapol.c \
            src/peap.c

DAEMON_SRC := src/util.c src/json.c src/config.c src/profile.c src/status.c \
              src/control.c src/logging.c src/servers.c src/net.c \
              src/transport.c src/connectivity.c src/dircomm.c \
              src/privateprops.c src/gbk_encode.c src/authmode.c \
              src/peap_tls.c src/supplicant.c src/daemon.c src/cli_args.c \
              src/main.c

TEST_SRC := tests/test_main.c tests/test_config.c tests/test_profile.c \
            tests/test_cli_args.c tests/test_json.c tests/test_status.c \
            tests/test_privateprops.c tests/test_dircomm.c
TEST_SUPPORT := src/util.c src/json.c src/config.c src/profile.c src/status.c \
                src/cli_args.c src/authmode.c src/privateprops.c src/gbk.c \
                src/rc4.c src/obfuscate.c src/crc16.c src/dircomm.c src/des.c

BIN := build/vectorcheck
AUTH := build/ruijie-auth
CUNIT := build/cunit

VERSION_DEFS = -DRJ_VERSION='"$(VERSION)"' -DRJ_COMMIT='"$(COMMIT)"' \
               -DRJ_PLATFORM='"$(PLATFORM)"'

all: $(BIN)

$(BIN): $(CORE_SRC) src/vectorcheck.c include/proto.h
	@mkdir -p build
	$(CC) $(CFLAGS) -o $@ $(CORE_SRC) src/vectorcheck.c $(LDFLAGS)

force:

$(AUTH): force $(CORE_SRC) $(DAEMON_SRC) include/proto.h include/util.h
	@mkdir -p build
	$(CC) $(CFLAGS) $(VERSION_DEFS) -I$(MBEDTLS_DIR)/include \
		-o $@ $(CORE_SRC) $(DAEMON_SRC) \
		$(MBEDTLS_DIR)/lib/libmbedtls.a \
		$(MBEDTLS_DIR)/lib/libmbedx509.a \
		$(MBEDTLS_DIR)/lib/libmbedcrypto.a \
		-lpthread $(LDFLAGS)

daemon: $(AUTH)

# Static mipsel binary. The SDK toolchain and a mipsel mbedTLS build are
# required; see scripts/build-mbedtls-static.sh.
mipsel:
	$(MAKE) $(AUTH) CC="$(MIPS_CC)" PLATFORM=linux/mips \
		CFLAGS="-O2 -std=c99 -Wall -Wextra -Iinclude \
			-D_POSIX_C_SOURCE=200809L -D_DEFAULT_SOURCE \
			-ffunction-sections -fdata-sections" \
		LDFLAGS="-static -Wl,--gc-sections"

$(CUNIT): $(TEST_SRC) $(TEST_SUPPORT) include/util.h tests/test.h
	@mkdir -p build
	$(CC) $(CFLAGS) -Iinclude -Itests -o $@ $(TEST_SRC) $(TEST_SUPPORT) \
		-lpthread $(LDFLAGS)

check: $(BIN) $(CUNIT)
	./$(BIN) vectors.txt
	./$(CUNIT)

clean:
	rm -rf build

.PHONY: all daemon mipsel check clean force
