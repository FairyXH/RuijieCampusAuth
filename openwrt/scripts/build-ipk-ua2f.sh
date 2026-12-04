#!/bin/sh
set -eu

# Build the LuCI front-end for UA2F as an architecture-independent ipk.
#
# The UA2F daemon itself comes from the OpenWrt package feed; this package
# only ships the menu entry, the ACL, the settings view and the zh-cn
# catalog, so it installs on every architecture.

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${OUT_DIR:-"$ROOT/build"}
VERSION=${VERSION:-1.0.0}
LUCI="$ROOT/luci-app-ua2f"
IPK="$OUT/ipk/luci-app-ua2f_${VERSION}_all.ipk"
STAGE="$OUT/ipk/stage-ua2f"
DATA="$STAGE/data"
CONTROL="$STAGE/control"

rm -rf "$STAGE"
mkdir -p "$DATA" "$CONTROL"

put() {
	mkdir -p "$DATA/$(dirname "$2")"
	cp "$1" "$DATA/$2"
	chmod "$3" "$DATA/$2"
}

put "$LUCI/root/usr/share/luci/menu.d/luci-app-ua2f.json" \
	usr/share/luci/menu.d/luci-app-ua2f.json 0644
put "$LUCI/root/usr/share/rpcd/acl.d/luci-app-ua2f.json" \
	usr/share/rpcd/acl.d/luci-app-ua2f.json 0644

for js in "$LUCI"/htdocs/luci-static/resources/view/ua2f/*.js; do
	put "$js" "www/luci-static/resources/view/ua2f/$(basename "$js")" 0644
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
		"$LUCI/po/zh_Hans/ua2f.po" \
		"$STAGE/ua2f.zh-cn.lmo"
	put "$STAGE/ua2f.zh-cn.lmo" usr/lib/lua/luci/i18n/ua2f.zh-cn.lmo 0644
	rm -f "$STAGE/ua2f.zh-cn.lmo"
else
	echo "warning: python3 not found, skipping zh-cn catalog" >&2
fi

SIZE=$(du -sk "$DATA" | awk '{print $1}')

cat > "$CONTROL/control" <<EOF
Package: luci-app-ua2f
Version: $VERSION
Depends: libc, luci-base, rpcd
Source: luci-app-ua2f
SourceName: luci-app-ua2f
License: MIT
Section: luci
Architecture: all
Installed-Size: $SIZE
Maintainer: YG
Description: LuCI settings for UA2F (User-Agent rewriting, campus disguise).
EOF

echo "Description: LuCI settings for UA2F." >>"$CONTROL/control"

mkdir -p "$OUT/ipk"
( cd "$STAGE" && {
	printf '2.0\n' >debian-binary
	tar -czf control.tar.gz -C control .
	tar -czf data.tar.gz -C data .
	tar -czf "$IPK" ./debian-binary ./control.tar.gz ./data.tar.gz
} )

echo "built: $IPK"
