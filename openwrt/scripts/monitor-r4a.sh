#!/bin/sh
# Read-only health probe for the R4A production router.
#
# Prints key=value lines for one sample. Never changes device state: no uci
# writes, no service restarts, no sysupgrade. The caller appends the values to
# a CSV; this script only reports what the running system says.
#
#   sh openwrt/scripts/monitor-r4a.sh
#
# Override with R4A_KEY / R4A_KNOWN_HOSTS / R4A_TARGET.

set -u

KEY=${R4A_KEY:-D:/Important/SSH/R4A_10.0.0.1_22_root}
KH=${R4A_KNOWN_HOSTS:-D:/Important/SSH/R4A_10.0.0.1_22_known_hosts}
TARGET=${R4A_TARGET:-root@10.0.0.1}

SAMPLE_EPOCH=$(date +%s)
SAMPLE_TIME=$(date '+%Y-%m-%d %H:%M:%S')
echo "sample_epoch=$SAMPLE_EPOCH"
echo "sample_time=$SAMPLE_TIME"

if ! out=$(ssh -i "$KEY" -o StrictHostKeyChecking=no -o UserKnownHostsFile="$KH" \
	-o ConnectTimeout=8 -o BatchMode=yes "$TARGET" 'sh -s' 2>/dev/null <<'REMOTE'
set -u
p() { echo "$1=$2"; }

p host "$(cat /proc/sys/kernel/hostname)"
p boot_id "$(cat /proc/sys/kernel/random/boot_id 2>/dev/null)"
p uptime_s "$(cut -d. -f1 /proc/uptime)"
set -- $(cat /proc/loadavg)
p load1 "$1"; p load5 "$2"; p load15 "$3"
awk '/^MemTotal:/{print "mem_total_kb="$2} /^MemAvailable:/{print "mem_avail_kb="$2}' /proc/meminfo
set -- $(df -k /overlay | tail -n1)
p overlay_used_kb "$3"
p overlay_free_kb "$4"

route=$(ip -4 route show default 2>/dev/null | head -n1)
p wan_dev "$(echo "$route" | sed -n 's/.* dev \([^ ]*\).*/\1/p')"
p wan_gw "$(echo "$route" | sed -n 's/^default via \([^ ]*\).*/\1/p')"

p net_loss "$(ping -c 3 -W 2 223.5.5.5 2>/dev/null | sed -n 's/.*, \([0-9]*\)% packet loss.*/\1/p')"
p net_rtt "$(ping -c 3 -W 2 223.5.5.5 2>/dev/null | sed -n 's|.*min/avg/max = [0-9.]*/\([0-9.]*\)/.*|\1|p')"
gw=$(echo "$route" | sed -n 's/^default via \([^ ]*\).*/\1/p')
if [ -n "$gw" ]; then
	p gw_loss "$(ping -c 3 -W 2 "$gw" 2>/dev/null | sed -n 's/.*, \([0-9]*\)% packet loss.*/\1/p')"
	p gw_rtt "$(ping -c 3 -W 2 "$gw" 2>/dev/null | sed -n 's|.*min/avg/max = [0-9.]*/\([0-9.]*\)/.*|\1|p')"
else
	p gw_loss ""; p gw_rtt ""
fi

zt=$(zerotier-cli info 2>/dev/null || true)
p zt_id "$(echo "$zt" | awk '{print $3}')"
p zt_state "$(echo "$zt" | awk '{print $5}')"
net=$(zerotier-cli listnetworks 2>/dev/null | awk 'NR==2{print $3" "$6" "$NF}')
p zt_net "$(echo "$net" | cut -d' ' -f1)"
p zt_net_state "$(echo "$net" | cut -d' ' -f2)"
p zt_addr "$(echo "$net" | cut -d' ' -f3)"
p zt_peers_direct "$(zerotier-cli peers 2>/dev/null | grep -c ' DIRECT ')"

p radios "$(iwinfo 2>/dev/null | grep -c 'ESSID:')"
clients=0
for i in $(iwinfo 2>/dev/null | awk '/ESSID:/{print $1}'); do
	n=$(iwinfo "$i" assoclist 2>/dev/null | wc -l)
	clients=$((clients + n))
done
p wifi_clients "$clients"
p wifi_ssids "$(iwinfo 2>/dev/null | sed -n "s/.*ESSID: \"\(.*\)\"/\1/p" | tr '\n' ',')"

p leases "$(wc -l < /tmp/dhcp.leases 2>/dev/null || echo 0)"
p conntrack "$(wc -l < /proc/net/nf_conntrack 2>/dev/null || echo 0)"
p ct_max "$(cat /proc/sys/net/netfilter/nf_conntrack_max 2>/dev/null || echo 0)"

for i in br-lan wan; do
	[ -d "/sys/class/net/$i" ] || continue
	p "${i}_rx_err" "$(cat /sys/class/net/$i/statistics/rx_errors 2>/dev/null || echo 0)"
	p "${i}_tx_err" "$(cat /sys/class/net/$i/statistics/tx_errors 2>/dev/null || echo 0)"
	p "${i}_rx_drop" "$(cat /sys/class/net/$i/statistics/rx_dropped 2>/dev/null || echo 0)"
	p "${i}_tx_drop" "$(cat /sys/class/net/$i/statistics/tx_dropped 2>/dev/null || echo 0)"
done

p proc_zerotier "$(ps | grep -c '[z]erotier-one')"
p proc_dnsmasq "$(ps | grep -c '[d]nsmasq')"
p proc_uhttpd "$(ps | grep -c '[u]httpd')"
p proc_hostapd "$(ps | grep -c '[h]ostapd')"
p proc_netifd "$(ps | grep -c '[n]etifd')"

p kerr "$(dmesg 2>/dev/null | grep -cE 'Call Trace|Oops|panic|BUG:|kernel NULL')"
p logerr "$(logread 2>/dev/null | grep -E 'daemon\.err|user\.err|kern\.err' |
	grep -vcE 'luci: accepted login')"
# Significant errors: drop boot-time IPv6 chatter, DT warnings, the daemon's
# own banners and the nlbwmon buffer cap (queued fix, tracked separately).
p logerr_sig "$(logread 2>/dev/null | grep -E 'daemon\.err|user\.err|kern\.err' |
	grep -vcE 'nlbwmon\[[0-9]+\]: (The netlink|by the kernel|at least 524288|Netlink receive failure|Unable to dump)|Starting (V6 )?Control Plane|Control Plane Stop|luci: accepted login|Failed to send (RS|SOLICIT).*(Network unreachable|Address not available)|OF: Bad cell count')"
p logerr_tail "$(logread 2>/dev/null | grep -E 'daemon\.err|user\.err|kern\.err' |
	grep -vE 'nlbwmon\[[0-9]+\]: (The netlink|by the kernel|at least 524288|Netlink receive failure|Unable to dump)|Starting (V6 )?Control Plane|Control Plane Stop|luci: accepted login|Failed to send (RS|SOLICIT).*(Network unreachable|Address not available)|OF: Bad cell count' |
	tail -n 1 | cut -c1-160)"
p reboot_marker "$(dmesg 2>/dev/null | grep -icE 'reboot: Restarting system|systemd-shutdown')"
REMOTE
); then
	out=""
	status=down
else
	status=up
fi

printf '%s\n' "$out"
echo "status=$status"

# Optional sample log. With --csv FILE the probe appends one fixed-order row
# and prints the previous row's values as prev_* so the caller can compute
# deltas without parsing the file itself.
CSV=""
case "${1:-}" in --csv) CSV=${2:-} ;; esac
if [ -n "$CSV" ]; then
	FIELDS="sample_time status boot_id uptime_s load1 load5 load15 mem_avail_kb overlay_free_kb wan_dev net_loss net_rtt gw_loss gw_rtt zt_state zt_net_state zt_addr zt_peers_direct radios wifi_clients leases conntrack ct_max br-lan_rx_drop br-lan_rx_err wan_rx_err wan_tx_err proc_zerotier proc_dnsmasq proc_uhttpd proc_hostapd kerr logerr logerr_sig logerr_tail"
	mkdir -p "$(dirname "$CSV")" 2>/dev/null || true
	[ -s "$CSV" ] || printf '%s\n' "$FIELDS" | tr ' ' ',' >>"$CSV"

	if [ "$(wc -l <"$CSV")" -gt 1 ]; then
		last=$(tail -n1 "$CSV")
		i=1
		for f in $FIELDS; do
			echo "prev_$f=$(printf '%s' "$last" | cut -d, -f"$i")"
			i=$((i + 1))
		done
	fi

	row=""
	sep=""
	for f in $FIELDS; do
		if [ "$f" = status ]; then
			v=$status
		elif [ "$f" = sample_time ]; then
			v=$SAMPLE_TIME
		else
			v=$(printf '%s\n' "$out" | sed -n "s/^$f=//p" | head -n1)
		fi
		v=$(printf '%s' "$v" | tr ',' ';' | tr -d '"')
		row="$row$sep$v"
		sep=","
	done
	printf '%s\n' "$row" >>"$CSV"
fi
