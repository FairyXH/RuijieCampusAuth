#!/bin/sh
set -eu

# Build one OpenWrt profile from a profile env file.
#
#   sh scripts/build-target.sh scripts/profiles/xiaomi_mi-router-4a-gigabit.env
#
# The env file supplies TARGET/SUBTARGET/PROFILE/ARCH/GOARCH/TIER/UA.
# Package tiers live in scripts/packages/<tier>.txt; the selected UA ipk
# and the freshly built ruijie-auth ipk are appended automatically.

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
PROFILE_ENV=${1:?usage: build-target.sh <profile.env>}
[ -f "$PROFILE_ENV" ] || PROFILE_ENV="$ROOT/$PROFILE_ENV"
[ -f "$PROFILE_ENV" ] || { echo "profile env not found: $1" >&2; exit 2; }
. "$PROFILE_ENV"

: "${TARGET:?TARGET missing}"
: "${SUBTARGET:?SUBTARGET missing}"
: "${PROFILE:?PROFILE missing}"
: "${ARCH:?ARCH missing}"
: "${GOARCH:?GOARCH missing}"
TIER=${TIER:-lite}
UA=${UA:-ua2f}
VERSION=${VERSION:-0.11.5}
OWRT_VERSION=${OWRT_VERSION:-24.10.8}
JOBS=${JOBS:-$(nproc 2>/dev/null || echo 4)}
OUT=${OUT_DIR:-"$ROOT/build"}

TARGET_DASH=$(echo "$TARGET-$SUBTARGET" | tr '/' '-')
IB_NAME="openwrt-imagebuilder-${OWRT_VERSION}-${TARGET_DASH}.Linux-x86_64"
IB=${IB_DIR:-"$OUT/ib/$IB_NAME"}
if [ ! -d "$IB" ] && [ -d "/opt/openwrt/$IB_NAME" ]; then
	IB="/opt/openwrt/$IB_NAME"
fi
if [ ! -d "$IB" ]; then
	IB=$(sh "$ROOT/scripts/fetch-imagebuilder.sh" "$TARGET" "$SUBTARGET" "$OUT/ib")
fi

# Point the Image Builder's repositories at a reachable mirror; override
# with MIRROR=official.
MIRROR=${MIRROR:-https://mirrors.tuna.tsinghua.edu.cn/openwrt}
[ "$MIRROR" = "official" ] && MIRROR=https://downloads.openwrt.org
if [ -f "$IB/repositories.conf" ]; then
	sed -i \
		-e "s|https://downloads.openwrt.org|${MIRROR}|g" \
		-e "s|https://mirrors.tuna.tsinghua.edu.cn/openwrt|${MIRROR}|g" \
		"$IB/repositories.conf"
fi

echo "== target:   $TARGET/$SUBTARGET"
echo "== profile:  $PROFILE"
echo "== arch:     $ARCH ($GOARCH)"
echo "== tier:     $TIER"
echo "== ua:       $UA"
echo "== version:  $VERSION"
echo "== builder:  $IB"
echo "== mirror:   $MIRROR"

# Authenticator (C port) ipk for this architecture.
AUTH_C_VERSION=${AUTH_C_VERSION:-0.15.0-c3}
AUTH_IPK="$OUT/ipk-c/ruijie-auth_${AUTH_C_VERSION}_${ARCH}.ipk"
if [ ! -f "$AUTH_IPK" ]; then
	PATH="${TOOLCHAIN_BIN:-$HOME/src/sdk-24.10.8/staging_dir/toolchain-mipsel_24kc_gcc-13.3.0_musl/bin}:$PATH" \
		VERSION="$AUTH_C_VERSION" PKG_ARCH="$ARCH" \
		sh "$ROOT/scripts/build-ipk-ruijie-auth-c.sh"
fi
[ -f "$AUTH_IPK" ] || { echo "missing $AUTH_IPK" >&2; exit 2; }

# Link keep-alive (C port) ipk. 112KB, so the lite image carries it too.
NETALIVE_C_VERSION=${NETALIVE_C_VERSION:-0.5.0-c3}
NETALIVE_IPK="$OUT/ipk/netalive_${NETALIVE_C_VERSION}_${ARCH}.ipk"
if [ ! -f "$NETALIVE_IPK" ]; then
	VERSION="$NETALIVE_C_VERSION" PKG_ARCH="$ARCH" \
		sh "$ROOT/scripts/build-ipk-netalive-c.sh"
fi
[ -f "$NETALIVE_IPK" ] || { echo "missing $NETALIVE_IPK" >&2; exit 2; }

# Self-hostable VPN plugins, embedded per docs/FIRMWARE_PLUGIN_POLICY.md.
GNB_BIN=${GNB_BIN:-"$HOME/opengnb/gnb"}
OPENGNB_IPK="$OUT/ipk/opengnb_1.6.9_${ARCH}.ipk"
if [ ! -f "$OPENGNB_IPK" ]; then
	GNB_BIN="$GNB_BIN" VERSION=1.6.9 PKG_ARCH="$ARCH" sh "$ROOT/scripts/build-ipk-opengnb.sh"
fi
[ -f "$OPENGNB_IPK" ] || { echo "missing $OPENGNB_IPK" >&2; exit 2; }

N2N_IPK="$OUT/ipk/n2n_3.1.1_${ARCH}.ipk"
if [ ! -f "$N2N_IPK" ]; then
	VERSION=3.1.1 PKG_ARCH="$ARCH" sh "$ROOT/scripts/build-ipk-n2n.sh"
fi
[ -f "$N2N_IPK" ] || { echo "missing $N2N_IPK" >&2; exit 2; }

# UA3F/UA2F from the mirror (arch/package/version).
UA_IPK=
if [ "$UA" != "none" ]; then
	UA_VER=$(cat "$ROOT/ipk/$ARCH/$UA/latest.txt")
	UA_IPK="$ROOT/ipk/$ARCH/$UA/$UA_VER/${UA}_${UA_VER}_${ARCH}.ipk"
	[ -f "$UA_IPK" ] || { echo "missing $UA_IPK" >&2; exit 2; }
fi

# UA2F has no upstream LuCI app; ship ours so the feature is usable and
# translated from the web UI instead of uci-only.
UA2F_LUCI=
if [ "$UA" = "ua2f" ]; then
	UA2F_LUCI_VERSION=${UA2F_LUCI_VERSION:-1.0.0}
	VERSION="$UA2F_LUCI_VERSION" sh "$ROOT/scripts/build-ipk-ua2f.sh"
	UA2F_LUCI="$OUT/ipk/luci-app-ua2f_${UA2F_LUCI_VERSION}_all.ipk"
	[ -f "$UA2F_LUCI" ] || { echo "missing $UA2F_LUCI" >&2; exit 2; }
fi

# ZeroTier is forbidden in firmware images (docs/FIRMWARE_PLUGIN_POLICY.md):
# it depends on one vendor's central service. Refuse it here instead of
# silently wiring the daemon in; scripts/build-ipk-zerotier.sh still builds
# the LuCI page for a manual ipk install.
case " ${EXTRA_PACKAGES:-} " in
	*" zerotier "*)
		echo "error: zerotier must not be embedded (docs/FIRMWARE_PLUGIN_POLICY.md)" >&2
		exit 2
		;;
esac

# Optional LuCI theme; the vendor packages are architecture independent.
THEME_IPKS=
if [ "${THEME:-none}" = "vantage" ]; then
	for name in luci-theme-vantage luci-i18n-vantage-theme-zh-cn \
		luci-app-vantage luci-i18n-vantage-zh-cn; do
		ipk=$(ls "$ROOT"/vendor/${name}_*.ipk 2>/dev/null | head -n1)
		[ -n "$ipk" ] || { echo "missing vendor package: $name" >&2; exit 2; }
		THEME_IPKS="$THEME_IPKS $ipk"
	done
fi

PKG_FILE="$ROOT/scripts/packages/${TIER}.txt"
[ -f "$PKG_FILE" ] || { echo "missing $PKG_FILE" >&2; exit 2; }
# Comments and blank lines are documentation only; opkg must never see them.
PACKAGES=$(sed -e 's/#.*//' -e 's/[[:space:]]*$//' -e '/^$/d' "$PKG_FILE" | tr '\n' ' ')
[ -n "$UA_IPK" ] && PACKAGES="$PACKAGES $UA_IPK"
[ -n "$UA2F_LUCI" ] && PACKAGES="$PACKAGES $UA2F_LUCI"

PACKAGES="$PACKAGES $AUTH_IPK $NETALIVE_IPK $OPENGNB_IPK $N2N_IPK${THEME_IPKS} ${EXTRA_PACKAGES:-}"

# Files overlay: generic + board-specific.
STAGE="$OUT/stage/$PROFILE"
rm -rf "$STAGE"
mkdir -p "$STAGE"
# Curated generic overlay for matrix builds. Do not copy openwrt/files
# wholesale: it also contains R3G/full-image extras (mwan3, SQM, USB/IP,
# ua3f-scope, custom-packages).
for p in \
	etc/config/ruijie-auth \
	etc/config/sqm \
	etc/config/sqm_uplinks \
	etc/config/mwan3 \
	etc/config/watchcat \
	etc/config/https-dns-proxy \
	etc/init.d/ruijie-auth \
	etc/init.d/ruijie-disguise \
	etc/hotplug.d/iface/90-ruijie-auth \
	etc/hotplug.d/iface/05-autodetect \
	etc/hotplug.d/net/90-ruijie-usbwan \
	etc/sysctl.d/90-ruijie.conf \
	etc/sysctl.d/91-nlbwmon.conf \
	usr/sbin/fw-autodetect \
	usr/sbin/custom-packages-restore \
	etc/uci-defaults/99-custom-packages \
	lib/upgrade/keep.d/custom-packages \
	etc/uci-defaults/99-luci-cache-bust; do
	mkdir -p "$STAGE/$(dirname "$p")"
	cp -a "$ROOT/files/$p" "$STAGE/$p"
done
if [ -d "$ROOT/files/boards/common" ]; then
	cp -a "$ROOT/files/boards/common/." "$STAGE/"
fi
if [ -d "$ROOT/files/boards/$PROFILE" ]; then
	cp -a "$ROOT/files/boards/$PROFILE/." "$STAGE/"
fi
if [ -n "${EXTRA_FILES:-}" ]; then
	cp -a "$EXTRA_FILES/." "$STAGE/"
fi
# Wireless regulatory unlock (openwrt/kmods/README.md).  Both images replace
# the stock cfg80211.ko inside kmod-cfg80211; the opkg version is unchanged.
# UNLOCK_CFG80211=0 builds the stock regulatory behaviour.
UNLOCK_CFG80211=${UNLOCK_CFG80211:-1}
KVER=${KVER:-6.6.144}
if [ "$UNLOCK_CFG80211" = 1 ] && [ -f "$ROOT/kmods/$KVER/cfg80211.ko" ]; then
	mkdir -p "$STAGE/lib/modules/$KVER"
	cp -a "$ROOT/kmods/$KVER/cfg80211.ko" "$STAGE/lib/modules/$KVER/cfg80211.ko"
	echo "== cfg80211: staged wireless unlock module ($KVER)"
fi

# Overlay files copied by hand lose their mode; the detector and the hotplug
# handler must stay executable.
chmod 0755 "$STAGE/usr/sbin/fw-autodetect" \
	"$STAGE/etc/hotplug.d/iface/05-autodetect" \
	"$STAGE/etc/hotplug.d/iface/90-ruijie-auth" 2>/dev/null || true
chmod 0755 "$STAGE"/etc/uci-defaults/zz* 2>/dev/null || true

cd "$IB"
# Do not run `make clean`: it also removes dl/, the downloaded package cache,
# so a single flaky fetch aborts the image and the next attempt has to fetch
# every package again. The image target already recreates its target root, so
# only the scratch directory needs clearing.
rm -rf "$IB/tmp"
mkdir -p "$IB/tmp"
PATH=/opt/openwrt/gnu-bin:$PATH make image \
	PROFILE="$PROFILE" \
	PACKAGES="$PACKAGES" \
	FILES="$STAGE" \
	-j"$JOBS"

DEST="$ROOT/firmware/$TARGET/$SUBTARGET/$PROFILE/$VERSION"
mkdir -p "$DEST"
SRC="$IB/bin/targets/$TARGET/$SUBTARGET"
for f in "$SRC"/*"$PROFILE"*.bin; do
	[ -f "$f" ] || continue
	cp -f "$f" "$DEST/"
done
MANIFEST="$SRC/openwrt-${OWRT_VERSION}-${TARGET_DASH}-${PROFILE}.manifest"
[ -f "$MANIFEST" ] || MANIFEST="$SRC/openwrt-${OWRT_VERSION}-${TARGET_DASH}.manifest"
[ -f "$MANIFEST" ] && cp -f "$MANIFEST" "$DEST/openwrt-${OWRT_VERSION}-${TARGET_DASH}-${PROFILE}.manifest"

(
	cd "$DEST"
	sha256sum ./*.bin ./*.manifest >SHA256SUMS 2>/dev/null || true
)

MF="$DEST/openwrt-${OWRT_VERSION}-${TARGET_DASH}-${PROFILE}.manifest"
if [ -f "$MF" ]; then
	PKG_COUNT=$(wc -l <"$MF")
else
	PKG_COUNT=?
fi

{
	echo "版本: $VERSION"
	echo "构建时间: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
	echo "OpenWrt: $OWRT_VERSION"
	echo "Image Builder: $IB_NAME"
	echo "Target: $TARGET/$SUBTARGET"
	echo "Profile: $PROFILE"
	echo "架构: $ARCH"
	echo "Go: $GOARCH"
	echo "层: $TIER"
	echo "UA: $UA"
	echo "包数: $PKG_COUNT"
	if [ -f "$STAGE/lib/modules/$KVER/cfg80211.ko" ]; then
		echo "解锁模块: $(md5sum "$STAGE/lib/modules/$KVER/cfg80211.ko" | cut -d' ' -f1) ($KVER)"
	else
		echo "解锁模块: 无（官方 cfg80211）"
	fi
	echo
	echo "镜像:"
	ls -l "$DEST"/*.bin 2>/dev/null || true
} >"$DEST/BUILD_INFO.txt"

mkdir -p "$ROOT/firmware/$TARGET/$SUBTARGET/$PROFILE"
printf '%s\n' "$VERSION" >"$ROOT/firmware/$TARGET/$SUBTARGET/$PROFILE/latest.txt"

echo
echo "== output: $DEST"
ls -lh "$DEST"
