#!/bin/sh
set -eu

# Build a self-contained netalive ipk (daemon + LuCI + zh-cn catalog).
#
#   opkg install /tmp/netalive_<version>_mipsel_24kc.ipk
#
# /etc/config/netalive is a conffile, so sources and settings survive an
# upgrade. The package is pure userland: Go stdlib + nft, no kmod
# dependencies beyond firewall4 (part of every 24.10 image).

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
OUT=${OUT_DIR:-"$ROOT/build"}
VERSION=${VERSION:-0.1.0}
ARCH=${PKG_ARCH:-mipsel_24kc}
CORE="$ROOT/netalive"
LUCI="$ROOT/luci-app-netalive"
IPK="$OUT/ipk/netalive_${VERSION}_${ARCH}.ipk"
STAGE="$OUT/ipk/stage-netalive"
DATA="$STAGE/data"
CONTROL="$STAGE/control"
MIRROR_ROOT=${MIRROR_ROOT:-"$ROOT/ipk"}

VERSION="$VERSION" sh "$ROOT/scripts/build-go-netalive.sh"

rm -rf "$STAGE"
mkdir -p "$DATA" "$CONTROL"

put() {
	mkdir -p "$DATA/$(dirname "$2")"
	cp "$1" "$DATA/$2"
	chmod "$3" "$DATA/$2"
}

put "$OUT/netalive" usr/sbin/netalive 0755
put "$CORE/files/etc/init.d/netalive" etc/init.d/netalive 0755
put "$CORE/files/etc/config/netalive" etc/config/netalive 0644
put "$CORE/files/usr/sbin/netalive-ua3f-bypass" usr/sbin/netalive-ua3f-bypass 0755
put "$CORE/files/etc/uci-defaults/91-netalive-ua3f-bypass" etc/uci-defaults/91-netalive-ua3f-bypass 0755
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
Depends: libc, luci-base, rpcd, firewall4, nftables-json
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
# Use the outer tar.gz ipk layout (same as opkg-build output). The Image
# Builder's host opkg crashes on GNU ar archives here.
rm -f "$IPK"
( cd "$STAGE" && tar --owner=0 --group=0 --numeric-owner -czf "$IPK" \
	./debian-binary ./control.tar.gz ./data.tar.gz )

echo "ipk: $IPK"

# Mirror the artifact into the repo's prebuilt tree.
if [ "$ARCH" = "mipsel_24kc" ] && [ -d "$MIRROR_ROOT/mipsel_24kc" ]; then
	dst="$MIRROR_ROOT/$ARCH/netalive/$VERSION"
	mkdir -p "$dst"
	cp -f "$IPK" "$dst/"
	( cd "$dst" && sha256sum ./*.ipk >SHA256SUMS )
	printf '%s\n' "$VERSION" >"$MIRROR_ROOT/$ARCH/netalive/latest.txt"
	echo "mirror: $dst"
fi
