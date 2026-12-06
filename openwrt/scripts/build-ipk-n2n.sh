#!/bin/sh
set -eu

# Build N2N (edge + supernode) as an ipk.
#
#   EDGE_BIN=$HOME/n2n/edge SUPERNODE_BIN=$HOME/n2n/supernode \
#     sh scripts/build-ipk-n2n.sh
#
# The binaries are cross-compiled for mipsel_24kc without OpenSSL; the
# built-in Speck cipher (-A3) is used.

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${OUT_DIR:-"$ROOT/build"}
VERSION=${VERSION:-3.1.1}
ARCH=${PKG_ARCH:-mipsel_24kc}
EDGE_BIN=${EDGE_BIN:-"$HOME/n2n/edge"}
SUPERNODE_BIN=${SUPERNODE_BIN:-"$HOME/n2n/supernode"}
SRC="$ROOT/n2n/files"
LUCI="$ROOT/luci-app-n2n"
IPK="$OUT/ipk/n2n_${VERSION}_${ARCH}.ipk"
STAGE="$OUT/ipk/stage-n2n"
DATA="$STAGE/data"
CONTROL="$STAGE/control"

[ -x "$EDGE_BIN" ] || { echo "error: edge binary not found: $EDGE_BIN" >&2; exit 1; }
[ -x "$SUPERNODE_BIN" ] || { echo "error: supernode binary not found: $SUPERNODE_BIN" >&2; exit 1; }

rm -rf "$STAGE"
mkdir -p "$DATA" "$CONTROL"

put() {
	mkdir -p "$DATA/$(dirname "$2")"
	cp "$1" "$DATA/$2"
	chmod "$3" "$DATA/$2"
}

put "$EDGE_BIN" usr/sbin/edge 0755
put "$SUPERNODE_BIN" usr/sbin/supernode 0755
put "$SRC/etc/init.d/n2n" etc/init.d/n2n 0755
put "$SRC/etc/config/n2n" etc/config/n2n 0644
put "$SRC/usr/sbin/n2n-status" usr/sbin/n2n-status 0755
put "$LUCI/root/usr/share/luci/menu.d/luci-app-n2n.json" \
	usr/share/luci/menu.d/luci-app-n2n.json 0644
put "$LUCI/root/usr/share/rpcd/acl.d/luci-app-n2n.json" \
	usr/share/rpcd/acl.d/luci-app-n2n.json 0644
put "$LUCI/htdocs/luci-static/resources/view/n2n/n2n.js" \
	www/luci-static/resources/view/n2n/n2n.js 0644

PYTHON=""
for candidate in python3 python; do
	if command -v "$candidate" >/dev/null 2>&1; then
		PYTHON=$candidate
		break
	fi
done
if [ -n "$PYTHON" ]; then
	"$PYTHON" "$ROOT/scripts/po2lmo.py" \
		"$LUCI/po/zh_Hans/n2n.po" \
		"$STAGE/n2n.zh-cn.lmo"
	put "$STAGE/n2n.zh-cn.lmo" usr/lib/lua/luci/i18n/n2n.zh-cn.lmo 0644
	rm -f "$STAGE/n2n.zh-cn.lmo"
else
	echo "warning: python3 not found, skipping zh-cn catalog" >&2
fi

SIZE=$(du -sk "$DATA" | awk '{print $1}')

cat > "$CONTROL/control" <<EOF
Package: n2n
Version: $VERSION
Depends: libc, kmod-tun, libgcc1
Source: n2n
SourceName: n2n
License: GPL-3.0
Section: net
Architecture: $ARCH
Installed-Size: $SIZE
Maintainer: YG
Description: Lightweight P2P virtual LAN (edge and supernode).
EOF

printf '/etc/config/n2n\n' > "$CONTROL/conffiles"

cat > "$CONTROL/postinst" <<'EOF'
#!/bin/sh
[ -n "${IPKG_INSTROOT:-}" ] && exit 0
chmod 644 /etc/config/n2n 2>/dev/null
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
