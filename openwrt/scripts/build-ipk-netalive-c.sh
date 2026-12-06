#!/bin/sh
set -eu

# Build the C rewrite of netalive as an ipk.
#
#   SDK=/home/zhang/src/sdk-24.10.8 \
#   sh scripts/build-ipk-netalive-c.sh
#
# Requires libcurl headers/libs from the SDK target staging dir (build
# them once with `make package/feeds/packages/curl/compile`). The
# binary links dynamically against libcurl4, which every 24.10 image
# that ships curl already carries.
#
# Output: build/ipk/netalive_0.5.0-c1_mipsel_24kc.ipk

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${OUT_DIR:-"$ROOT/build"}
VERSION=${VERSION:-0.5.0-c1}
ARCH=${PKG_ARCH:-mipsel_24kc}
SDK=${SDK:-"$HOME/src/sdk-24.10.8"}
TOOLCHAIN="$SDK/staging_dir/toolchain-mipsel_24kc_gcc-13.3.0_musl"
STAGING="$SDK/staging_dir/target-mipsel_24kc_musl"
CORE="$ROOT/netalive-c"
ASSETS="$ROOT/netalive-c/files"
LUCI="$ROOT/luci-app-netalive"
IPK="$OUT/ipk/netalive_${VERSION}_${ARCH}.ipk"
STAGE="$OUT/ipk/stage-netalive-c"
DATA="$STAGE/data"
CONTROL="$STAGE/control"
CBUILD="$OUT/ipk/cbuild"

CC="$TOOLCHAIN/bin/mipsel-openwrt-linux-musl-gcc"
STRIP="$TOOLCHAIN/bin/mipsel-openwrt-linux-musl-strip"
if [ ! -x "$CC" ]; then
	echo "error: cross compiler not found: $CC" >&2
	echo "set SDK to the OpenWrt 24.10.8 SDK directory" >&2
	exit 1
fi
[ -x "$STRIP" ] || STRIP="${CC%-gcc}-strip"
if [ ! -d "$STAGING/usr/include/curl" ]; then
	echo "error: libcurl headers missing under $STAGING/usr/include/curl" >&2
	echo "build them first:" >&2
	echo "  cd $SDK && ./scripts/feeds update -a && ./scripts/feeds install curl" >&2
	echo "  make package/feeds/packages/curl/compile" >&2
	exit 1
fi

make -C "$CORE" BUILD_DIR="$CBUILD" CC="$CC" \
	STAGING_DIR="$STAGING" \
	CFLAGS="-O2 -std=gnu11 -Wall -Wextra -DNA_VERSION=\"\\\"$VERSION\\\"\" -DNA_COMMIT=\"\\\"$VERSION\\\"\" -I$STAGING/usr/include" \
	LDFLAGS="-L$STAGING/usr/lib" \
	CURL_LIBS="-lcurl"

# OpenWrt ipks ship stripped binaries.
"$STRIP" "$CBUILD/netalive"
BIN_SIZE=$(wc -c <"$CBUILD/netalive")
echo "binary: $BIN_SIZE bytes (stripped)"

rm -rf "$STAGE"
mkdir -p "$DATA" "$CONTROL"

put() {
	mkdir -p "$DATA/$(dirname "$2")"
	cp "$1" "$DATA/$2"
	chmod "$3" "$DATA/$2"
}

put "$CBUILD/netalive" usr/sbin/netalive 0755
put "$ASSETS/etc/init.d/netalive" etc/init.d/netalive 0755
put "$ASSETS/etc/config/netalive" etc/config/netalive 0644
put "$ASSETS/usr/sbin/netalive-ua3f-bypass" usr/sbin/netalive-ua3f-bypass 0755
put "$ASSETS/etc/uci-defaults/91-netalive-ua3f-bypass" etc/uci-defaults/91-netalive-ua3f-bypass 0755
put "$LUCI/root/etc/uci-defaults/90-netalive" etc/uci-defaults/90-netalive 0755
put "$LUCI/root/usr/share/luci/menu.d/luci-app-netalive.json" \
	usr/share/luci/menu.d/luci-app-netalive.json 0644
put "$LUCI/root/usr/share/rpcd/acl.d/luci-app-netalive.json" \
	usr/share/rpcd/acl.d/luci-app-netalive.json 0644

for js in "$LUCI"/htdocs/luci-static/resources/view/netalive/*.js; do
	put "$js" "www/luci-static/resources/view/netalive/$(basename "$js")" 0644
done

# LuCI merges every /usr/lib/lua/luci/i18n/<domain>.<lang>.lmo for the
# selected language, so ship the compiled Chinese catalog.
PYTHON=""
for candidate in python3 python; do
	if command -v "$candidate" >/dev/null 2>&1; then
		PYTHON=$candidate
		break
	fi
done
if [ -n "$PYTHON" ]; then
	"$PYTHON" "$ROOT/scripts/po2lmo.py" \
		"$LUCI/po/zh_Hans/netalive.po" \
		"$STAGE/netalive.zh-cn.lmo"
	put "$STAGE/netalive.zh-cn.lmo" usr/lib/lua/luci/i18n/netalive.zh-cn.lmo 0644
	rm -f "$STAGE/netalive.zh-cn.lmo"
else
	echo "warning: python3 not found, skipping zh-cn catalog" >&2
fi

SIZE=$(du -sk "$DATA" | awk '{print $1}')

cat > "$CONTROL/control" <<EOF
Package: netalive
Version: $VERSION
Depends: libc, luci-base, rpcd, firewall4, nftables-json, libcurl4, ca-bundle, libgcc1
Source: netalive
SourceName: netalive
License: MIT
Section: net
Architecture: $ARCH
Installed-Size: $SIZE
Maintainer: YG
Description: Keep the campus line busy with capped dummy traffic while other devices are idle.
EOF

# Keep sources and settings across an ipk upgrade.
printf '/etc/config/netalive\n' > "$CONTROL/conffiles"

cat > "$CONTROL/postinst" <<'EOF'
#!/bin/sh
[ -n "${IPKG_INSTROOT:-}" ] && exit 0
chmod 644 /etc/config/netalive 2>/dev/null
# Make rpcd pick up the new ACL and LuCI pick up the new menu entries
# when installed via opkg on a running system.
killall -HUP rpcd 2>/dev/null
/etc/init.d/netalive enable >/dev/null 2>&1 || true
/etc/init.d/netalive restart >/dev/null 2>&1 || true
exit 0
EOF
chmod 0755 "$CONTROL/postinst"

( cd "$DATA" && tar --owner=0 --group=0 --numeric-owner -czf "$STAGE/data.tar.gz" . )
( cd "$CONTROL" && tar --owner=0 --group=0 --numeric-owner -czf "$STAGE/control.tar.gz" \
	./control ./conffiles ./postinst )
printf '2.0\n' > "$STAGE/debian-binary"
rm -f "$IPK"
( cd "$STAGE" && tar --owner=0 --group=0 --numeric-owner -czf "$IPK" \
	./debian-binary ./control.tar.gz ./data.tar.gz )

echo "ipk: $IPK"
