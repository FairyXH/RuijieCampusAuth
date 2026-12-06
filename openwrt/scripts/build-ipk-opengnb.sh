#!/bin/sh
set -eu

# Build the OpenGNB node as an ipk (plugin, never embedded in an image).
#
#   GNB_BIN=$HOME/opengnb/gnb sh scripts/build-ipk-opengnb.sh
#
# The binary is cross-compiled for mipsel_24kc from the pinned upstream
# tree (see docs/FIRMWARE_PLUGIN_POLICY.md). Output:
#   build/ipk/opengnb_<ver>_mipsel_24kc.ipk

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${OUT_DIR:-"$ROOT/build"}
VERSION=${VERSION:-1.6.9}
ARCH=${PKG_ARCH:-mipsel_24kc}
GNB_BIN=${GNB_BIN:-"$HOME/opengnb/gnb"}
SRC="$ROOT/opengnb/files"
LUCI="$ROOT/luci-app-opengnb"
IPK="$OUT/ipk/opengnb_${VERSION}_${ARCH}.ipk"
STAGE="$OUT/ipk/stage-opengnb"
DATA="$STAGE/data"
CONTROL="$STAGE/control"

[ -x "$GNB_BIN" ] || {
	echo "error: gnb binary not found: $GNB_BIN" >&2
	exit 1
}

rm -rf "$STAGE"
mkdir -p "$DATA" "$CONTROL"

put() {
	mkdir -p "$DATA/$(dirname "$2")"
	cp "$1" "$DATA/$2"
	chmod "$3" "$DATA/$2"
}

put "$GNB_BIN" usr/sbin/gnb 0755
put "$SRC/etc/init.d/opengnb" etc/init.d/opengnb 0755
put "$SRC/etc/config/opengnb" etc/config/opengnb 0644
put "$SRC/usr/sbin/opengnb-routes" usr/sbin/opengnb-routes 0755
put "$SRC/usr/sbin/opengnb-status" usr/sbin/opengnb-status 0755
put "$SRC/etc/uci-defaults/95-opengnb-firewall" \
	etc/uci-defaults/95-opengnb-firewall 0755
put "$LUCI/root/usr/share/luci/menu.d/luci-app-opengnb.json" \
	usr/share/luci/menu.d/luci-app-opengnb.json 0644
put "$LUCI/root/usr/share/rpcd/acl.d/luci-app-opengnb.json" \
	usr/share/rpcd/acl.d/luci-app-opengnb.json 0644
put "$LUCI/htdocs/luci-static/resources/view/opengnb/opengnb.js" \
	www/luci-static/resources/view/opengnb/opengnb.js 0644

PYTHON=""
for candidate in python3 python; do
	if command -v "$candidate" >/dev/null 2>&1; then
		PYTHON=$candidate
		break
	fi
done
if [ -n "$PYTHON" ]; then
	"$PYTHON" "$ROOT/scripts/po2lmo.py" \
		"$LUCI/po/zh_Hans/opengnb.po" \
		"$STAGE/opengnb.zh-cn.lmo"
	put "$STAGE/opengnb.zh-cn.lmo" usr/lib/lua/luci/i18n/opengnb.zh-cn.lmo 0644
	rm -f "$STAGE/opengnb.zh-cn.lmo"
else
	echo "warning: python3 not found, skipping zh-cn catalog" >&2
fi

SIZE=$(du -sk "$DATA" | awk '{print $1}')

cat > "$CONTROL/control" <<EOF
Package: opengnb
Version: $VERSION
Depends: libc, kmod-tun, zlib, libgcc1
Source: opengnb
SourceName: opengnb
License: GPL-3.0
Section: net
Architecture: $ARCH
Installed-Size: $SIZE
Maintainer: YG
Description: Decentralized P2P virtual LAN (OpenGNB node, lite mode).
EOF

printf '/etc/config/opengnb\n' > "$CONTROL/conffiles"

cat > "$CONTROL/postinst" <<'EOF'
#!/bin/sh
[ -n "${IPKG_INSTROOT:-}" ] && exit 0
chmod 644 /etc/config/opengnb 2>/dev/null
# Pick up the new menu entry and ACL on a running system.
killall -HUP rpcd 2>/dev/null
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
