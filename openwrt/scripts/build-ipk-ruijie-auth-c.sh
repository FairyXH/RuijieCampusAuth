#!/bin/sh
set -eu

# Build the drop-in ruijie-auth ipk from the C port.
#
#   scripts/build-ipk-ruijie-auth-c.sh
#
# Environment:
#   VERSION         package version           (default 0.15.0-c1)
#   PKG_ARCH        package architecture      (default mipsel_24kc)
#   MIPS_CC         OpenWrt SDK cross gcc
#   MIPS_STRIP      matching strip
#   MBEDTLS_DIR     static mbedTLS prefix for the target
#   OUT_DIR         build output directory    (default openwrt/build)
#   COMMIT          commit string baked into `ruijie-auth version`
#
# The package keeps the name `ruijie-auth`, so installing it replaces the Go
# build in place. /etc/config/ruijie-auth (and the wwan-watchdog config) are
# conffiles; existing accounts and settings survive an upgrade.
#
# The binary is fully static (dietlibc-free): the C daemon plus mbedTLS are
# the only payload. The postinst restarts the authenticator itself; it does
# not touch the disguise or wwan-watchdog services, which keep their own
# lifecycle from the firmware image.

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
CROOT="$ROOT/ruijie-auth-c"
OUT=${OUT_DIR:-"$ROOT/build"}
VERSION=${VERSION:-0.15.0-c2}
ARCH=${PKG_ARCH:-mipsel_24kc}
MIPS_CC=${MIPS_CC:-mipsel-openwrt-linux-musl-gcc}
if [ -z "${MIPS_STRIP:-}" ]; then
	case "$MIPS_CC" in
	*/*) MIPS_STRIP="$(dirname "$MIPS_CC")/mipsel-openwrt-linux-musl-strip" ;;
	*) MIPS_STRIP=mipsel-openwrt-linux-musl-strip ;;
	esac
fi
COMMIT=${COMMIT:-$(git -C "$ROOT/.." rev-parse --short HEAD 2>/dev/null || echo dev)}
LUCI="$ROOT/luci-app-ruijie-auth"
IPK="$OUT/ipk-c/ruijie-auth_${VERSION}_${ARCH}.ipk"
STAGE="$OUT/ipk-c/stage"
DATA="$STAGE/data"
CONTROL="$STAGE/control"

if [ -z "${MBEDTLS_DIR:-}" ]; then
	MBEDTLS_DIR="$CROOT/build/deps/mbedtls"
fi

make -C "$CROOT" mipsel MIPS_CC="$MIPS_CC" MBEDTLS_DIR="$MBEDTLS_DIR" \
	VERSION="$VERSION" COMMIT="$COMMIT" PLATFORM=linux/mips

rm -rf "$STAGE"
mkdir -p "$DATA" "$CONTROL" "$DATA/etc/ruijie-auth/profiles"

put() {
	mkdir -p "$DATA/$(dirname "$2")"
	cp "$1" "$DATA/$2"
	chmod "$3" "$DATA/$2"
}

cp "$CROOT/build/ruijie-auth" "$STAGE/ruijie-auth"
"$MIPS_STRIP" "$STAGE/ruijie-auth"
put "$STAGE/ruijie-auth" usr/sbin/ruijie-auth 0755
rm -f "$STAGE/ruijie-auth"

put "$ROOT/files/etc/init.d/ruijie-auth" etc/init.d/ruijie-auth 0755
put "$ROOT/files/etc/init.d/ruijie-disguise" etc/init.d/ruijie-disguise 0755
put "$ROOT/files/etc/config/ruijie-auth" etc/config/ruijie-auth 0600
put "$ROOT/files/etc/config/wwan-watchdog" etc/config/wwan-watchdog 0644
put "$ROOT/files/etc/init.d/wwan-watchdog" etc/init.d/wwan-watchdog 0755
put "$ROOT/files/etc/wwan-watchdog.sh" etc/wwan-watchdog.sh 0755
put "$ROOT/files/etc/sysctl.d/90-ruijie.conf" etc/sysctl.d/90-ruijie.conf 0644
put "$ROOT/files/etc/hotplug.d/iface/90-ruijie-auth" etc/hotplug.d/iface/90-ruijie-auth 0755
put "$ROOT/files/etc/hotplug.d/net/90-ruijie-usbwan" etc/hotplug.d/net/90-ruijie-usbwan 0755
put "$LUCI/root/etc/uci-defaults/90-ruijie-auth" etc/uci-defaults/90-ruijie-auth 0755
put "$LUCI/root/usr/share/luci/menu.d/luci-app-ruijie-auth.json" \
	usr/share/luci/menu.d/luci-app-ruijie-auth.json 0644
put "$LUCI/root/usr/share/rpcd/acl.d/luci-app-ruijie-auth.json" \
	usr/share/rpcd/acl.d/luci-app-ruijie-auth.json 0644

for js in "$LUCI"/htdocs/luci-static/resources/view/ruijie-auth/*.js; do
	put "$js" "www/luci-static/resources/view/ruijie-auth/$(basename "$js")" 0644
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
		"$LUCI/po/zh_Hans/ruijie-auth.po" \
		"$STAGE/ruijie-auth.zh-cn.lmo"
	put "$STAGE/ruijie-auth.zh-cn.lmo" usr/lib/lua/luci/i18n/ruijie-auth.zh-cn.lmo 0644
	rm -f "$STAGE/ruijie-auth.zh-cn.lmo"
else
	echo "warning: python3 not found, skipping zh-cn catalog" >&2
fi

SIZE=$(du -sk "$DATA" | awk '{print $1}')

cat > "$CONTROL/control" <<EOF
Package: ruijie-auth
Version: $VERSION
Depends: libc, luci-base, rpcd
Source: ruijie-auth
SourceName: ruijie-auth
License: MIT
Section: net
Architecture: $ARCH
Installed-Size: $SIZE
Maintainer: YG
Description: Ruijie campus network 802.1X authenticator (C) with LuCI management.
EOF

# Keep the user's accounts/settings/profile across an ipk upgrade.
printf '/etc/config/ruijie-auth\n/etc/config/wwan-watchdog\n' > "$CONTROL/conffiles"

cat > "$CONTROL/postinst" <<'EOF'
#!/bin/sh
[ -n "${IPKG_INSTROOT:-}" ] && exit 0
mkdir -p /etc/ruijie-auth/profiles
chmod 700 /etc/ruijie-auth /etc/ruijie-auth/profiles 2>/dev/null
chmod 600 /etc/config/ruijie-auth 2>/dev/null
/etc/init.d/ruijie-auth restart >/dev/null 2>&1 || true
exit 0
EOF
chmod 0755 "$CONTROL/postinst"

( cd "$DATA" && tar --owner=0 --group=0 --numeric-owner -czf "$STAGE/data.tar.gz" . )
( cd "$CONTROL" && tar --owner=0 --group=0 --numeric-owner -czf "$STAGE/control.tar.gz" \
	./control ./conffiles ./postinst )
printf '2.0\n' > "$STAGE/debian-binary"
# Keep the outer tar.gz ipk layout used by the existing Go package (the
# Image Builder's host opkg crashes on GNU ar archives here).
rm -f "$IPK"
( cd "$STAGE" && tar --owner=0 --group=0 --numeric-owner -czf "$IPK" \
	./debian-binary ./control.tar.gz ./data.tar.gz )

echo "ipk: $IPK"
