#!/bin/bash
# Deep check of a staged OpenWrt rootfs (the Image Builder root-ramips tree).
set -u
R=${1:?usage: check-rootfs.sh <root-ramips>}
Q=qemu-mipsel
BB="$R/bin/busybox"
fail=0
note() { printf '%-8s %s\n' "$1" "$2"; }

echo "== rootfs: $R"
echo "== size: $(du -sh "$R" | cut -f1)  files: $(find "$R" -type f | wc -l)"

echo
echo "== 1. shell syntax (image busybox under qemu)"
n=0; bad=0
while IFS= read -r f; do
    case "$(head -c 64 "$f" 2>/dev/null)" in
        *bash*|*python*) continue ;;
    esac
    if ! "$Q" -L "$R" "$BB" sh -n "$f" 2>/dev/null; then
        note FAIL "$f"; bad=$((bad+1))
    fi
    n=$((n+1))
done < <(find "$R/etc" -type f \( -path '*/init.d/*' -o -path '*/hotplug.d/*' -o -path '*/uci-defaults/*' -o -name '*.sh' \) ! -name '*.conf')
echo "   checked $n scripts, $bad failed"
[ "$bad" -ne 0 ] && fail=1

echo
echo "== 2. JSON validity (menu.d / acl.d)"
bad=0
while IFS= read -r f; do
    python3 -m json.tool "$f" >/dev/null 2>&1 || { note FAIL "$f"; bad=$((bad+1)); }
done < <(find "$R/usr/share/luci/menu.d" "$R/usr/share/rpcd/acl.d" -name '*.json' 2>/dev/null)
echo "   $(find "$R/usr/share/luci/menu.d" "$R/usr/share/rpcd/acl.d" -name '*.json' 2>/dev/null | wc -l) files, $bad invalid"
[ "$bad" -ne 0 ] && fail=1

echo
echo "== 3. uci can parse every config"
bad=0
for f in "$R"/etc/config/*; do
    b=$(basename "$f")
    if ! "$Q" -L "$R" "$R/sbin/uci" -c "$R/etc/config" show "$b" >/dev/null 2>"$R/tmp/uci.err"; then
        note FAIL "$b"; sed -n '1,3p' "$R/tmp/uci.err"; bad=$((bad+1))
    fi
done
rm -f "$R/tmp/uci.err"
echo "   $(ls "$R"/etc/config | wc -l) configs, $bad unparsable"
[ "$bad" -ne 0 ] && fail=1

echo
echo "== 4. rc.d symlinks resolve"
bad=0; n=0
for l in "$R"/etc/rc.d/*; do
    [ -L "$l" ] || continue
    n=$((n+1))
    t=$(readlink "$l")
    [ -e "$R/etc/rc.d/$t" ] || { note FAIL "$(basename "$l") -> $t"; bad=$((bad+1)); }
done
echo "   $n links, $bad dangling"
[ "$bad" -ne 0 ] && fail=1

echo
echo "== 5. ELF NEEDED libraries present"
bad=0; n=0
while IFS= read -r f; do
    head -c 4 "$f" | grep -q $'\x7fELF' || continue
    n=$((n+1))
    while IFS= read -r lib; do
        [ -z "$lib" ] && continue
        if [ -e "$R/lib/$lib" ] || [ -e "$R/usr/lib/$lib" ]; then continue; fi
        note MISSING "$(basename "$f") needs $lib"; bad=$((bad+1))
    done < <(readelf -d "$f" 2>/dev/null | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p')
done < <(find "$R/bin" "$R/sbin" "$R/usr/bin" "$R/usr/sbin" "$R/lib" "$R/usr/lib" -type f 2>/dev/null)
echo "   $n ELF files, $bad unresolved"
[ "$bad" -ne 0 ] && fail=1

echo
echo "== 6. LuCI menu paths have a view module"
bad=0; n=0
python3 - "$R" <<'PY'
import json, os, sys
R = sys.argv[1]
bad = 0
n = 0
root = os.path.join(R, "usr/share/luci/menu.d")
for name in sorted(os.listdir(root)):
    if not name.endswith(".json"):
        continue
    with open(os.path.join(root, name), encoding="utf-8") as fh:
        data = json.load(fh)
    for key, ent in data.items():
        act = ent.get("action") or {}
        if act.get("type") != "view":
            continue
        dep_fs = (ent.get("depends") or {}).get("fs") or {}
        n += 1
        path = act.get("path", "")
        js = os.path.join(R, "www/luci-static/resources/view", path + ".js")
        if not os.path.exists(js):
            guarded = any(k.endswith("/" + path + ".js") for k in dep_fs)
            if guarded:
                print("   SKIP  view", path, "(self-guarded by depends.fs)")
            else:
                print("   MISSING view", path, "from", name)
                bad += 1
print("   %d view entries, %d missing" % (n, bad))
sys.exit(1 if bad else 0)
PY
[ $? -ne 0 ] && fail=1

echo
echo "== 7. our zh-cn catalogs"
for d in ua2f zerotier ruijie-auth netalive; do
    f="$R/usr/lib/lua/luci/i18n/$d.zh-cn.lmo"
    if [ -e "$f" ]; then note OK "$d.zh-cn.lmo"; else note SKIP "$d (not in this image)"; fi
done

echo
echo "== 8. sensitive defaults"
grep -qE "^[[:space:]]*option Password[[:space:]]" "$R/etc/config/dropbear" 2>/dev/null && note WARN "dropbear has a password set"
[ -s "$R/etc/shadow" ] && awk -F: '$2!="" && $1=="root"{print "   WARN root has a password hash"}' "$R/etc/shadow"
note PASSWD "$(awk -F: '$1=="root"{print ($2==""?"empty":"set")}' "$R/etc/shadow" 2>/dev/null)"
note DROPBEAR "$(grep -c 'option PasswordAuth' "$R/etc/config/dropbear" 2>/dev/null) PasswordAuth setting(s)"

echo
echo "== 9. firmware defaults present"
# A stale build tree silently drops files added after the last sync, so check
# the ones the images depend on instead of trusting the copy.
if [ -f "$R/etc/config/nlbwmon" ]; then
    if [ -f "$R/etc/sysctl.d/91-nlbwmon.conf" ]; then
        note OK "91-nlbwmon.conf"
    else
        note FAIL "91-nlbwmon.conf missing (nlbwmon installed)"; fail=1
    fi
fi
if [ -f "$R/etc/config/zerotier" ]; then
    if [ -x "$R/etc/uci-defaults/zzz-zt-zone" ]; then
        note OK "zzz-zt-zone"
    else
        note FAIL "zzz-zt-zone missing or not executable (zerotier installed)"; fail=1
    fi
fi

echo
if [ "$fail" -eq 0 ]; then echo "RESULT: PASS"; else echo "RESULT: ISSUES FOUND"; fi
exit "$fail"
