#!/bin/sh
set -eu

# Build the LuCI front-end for ZeroTier as an architecture-independent ipk.
#
# Official OpenWrt ships the zerotier daemon but no LuCI app (checked against
# the 24.10.8 base/packages/luci/routing/telephony indexes), so this package
# supplies the menu entry, the ACL, the settings/status view and the zh-cn
# catalog. It depends on the daemon and only configures /etc/config/zerotier.

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${OUT_DIR:-"$ROOT/build"}
VERSION=${VERSION:-1.0.0}
LUCI="$ROOT/luci-app-zerotier"
IPK="$OUT/ipk/luci-app-zerotier_${VERSION}_all.ipk"
STAGE="$OUT/ipk/stage-zerotier"
DATA="$STAGE/data"
CONTROL="$STAGE/control"

rm -rf "$STAGE"
mkdir -p "$DATA" "$CONTROL"

put() {
	mkdir -p "$DATA/$(dirname "$2")"
	cp "$1" "$DATA/$2"
	chmod "$3" "$DATA/$2"
}

put "$LUCI/root/usr/share/luci/menu.d/luci-app-zerotier.json" \
	usr/share/luci/menu.d/luci-app-zerotier.json 0644
put "$LUCI/root/usr/share/rpcd/acl.d/luci-app-zerotier.json" \
	usr/share/rpcd/acl.d/luci-app-zerotier.json 0644

for js in "$LUCI"/htdocs/luci-static/resources/view/zerotier/*.js; do
	put "$js" "www/luci-static/resources/view/zerotier/$(basename "$js")" 0644
done

PYTHON=""
for candidate in python3 python; do
	if command -v "$candidate" >/dev/null 2>&1; then
		PYTHON=$candidate
		break
	fi
done
if [ -n "$PYTHON" ]; then
	"$PYTHON" "$ROOT/scripts/po2lmo.py" \
		"$LUCI/po/zh_Hans/zerotier.po" \
		"$STAGE/zerotier.zh-cn.lmo"
	put "$STAGE/zerotier.zh-cn.lmo" usr/lib/lua/luci/i18n/zerotier.zh-cn.lmo 0644
	rm -f "$STAGE/zerotier.zh-cn.lmo"
else
	echo "warning: python3 not found, skipping zh-cn catalog" >&2
fi

SIZE=$(du -sk "$DATA" | awk '{print $1}')

cat > "$CONTROL/control" <<EOF
Package: luci-app-zerotier
Version: $VERSION
Depends: libc, luci-base, rpcd, zerotier
Source: luci-app-zerotier
SourceName: luci-app-zerotier
License: MIT
Section: luci
Architecture: all
Installed-Size: $SIZE
Maintainer: YG
Description: LuCI settings and status for ZeroTier.
EOF

mkdir -p "$OUT/ipk"
( cd "$STAGE" && {
	printf '2.0\n' >debian-binary
	tar -czf control.tar.gz -C control .
	tar -czf data.tar.gz -C data .
	tar -czf "$IPK" ./debian-binary ./control.tar.gz ./data.tar.gz
} )

echo "built: $IPK"
