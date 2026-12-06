#!/bin/sh
set -eu

# Build a static mbedTLS for the ruijie-auth daemon.
#
#   scripts/build-mbedtls-static.sh                 # host compiler
#   CC=mipsel-openwrt-linux-musl-gcc \
#     PREFIX=$HOME/work/ruijie/mbedtls-mipsel \
#     scripts/build-mbedtls-static.sh
#
# The tarball is fetched once into build/deps (or $CACHE_DIR) and verified
# against the release hash. Only the library archives and public headers are
# installed into $PREFIX; nothing outside the build tree is touched.

VERSION=3.6.7
SHA256=a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6
URL="https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${VERSION}/mbedtls-${VERSION}.tar.bz2"

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
CACHE_DIR=${CACHE_DIR:-"$ROOT/build/deps"}
PREFIX=${PREFIX:-"$ROOT/build/deps/mbedtls"}
CC=${CC:-cc}
AR=${AR:-ar}
JOBS=${JOBS:-4}

mkdir -p "$CACHE_DIR"
TARBALL="$CACHE_DIR/mbedtls-${VERSION}.tar.bz2"
SRC="$CACHE_DIR/mbedtls-${VERSION}"

if [ ! -f "$TARBALL" ]; then
	echo "fetching $URL" >&2
	if command -v curl >/dev/null 2>&1; then
		curl -sSL -o "$TARBALL" "$URL"
	else
		wget -q -O "$TARBALL" "$URL"
	fi
fi
if command -v sha256sum >/dev/null 2>&1; then
	echo "$SHA256  $TARBALL" | sha256sum -c - >/dev/null
else
	echo "warning: sha256sum unavailable, skipping hash check" >&2
fi
rm -rf "$SRC"
tar -xjf "$TARBALL" -C "$CACHE_DIR"
rm -rf "$PREFIX"
mkdir -p "$PREFIX/lib" "$PREFIX/include"

make -C "$SRC/library" CC="$CC" AR="$AR" CFLAGS="-Os -ffunction-sections -fdata-sections" static
cp "$SRC"/library/*.a "$PREFIX/lib/"
cp -R "$SRC/include/mbedtls" "$SRC/include/psa" "$PREFIX/include/"

echo "mbedtls $VERSION -> $PREFIX ($CC)" >&2
