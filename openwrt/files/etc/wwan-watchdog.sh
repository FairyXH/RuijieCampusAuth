#!/bin/sh
# Keep the wireless STA uplink (for example HXXY-WiFi) associated.
#
# Retry policy: one attempt every $interval seconds (default 3), forever.
# The campus WLAN accepts only a fraction of attempts, so the STA keeps trying
# instead of giving up. While ruijie-auth reports its night quiet window the
# cadence widens to $quiet_interval (default 60): that window closes PEAP on
# the campus WLAN too, and each rejected attempt bounces the wwan interface
# through netifd and floods mwan3 hotplug.
#
# A rejected EAP exchange leaves the network block TEMP-DISABLED inside
# wpa_supplicant. Plain ENABLE_NETWORK does not clear that flag in this build,
# but DISABLE_NETWORK followed by ENABLE_NETWORK does, and the next RECONNECT
# starts a fresh exchange immediately. That pair is the retry primitive here.
#
# While an exchange is in flight (ASSOCIATING/AUTHENTICATING/4WAY_HANDSHAKE)
# the loop only watches; poking there would abort the handshake every tick.
#
# Part of the RuijieCampusAuth OpenWrt image (openwrt/files).

TAG="wwan-watchdog"

cfg() {
	uci -q get "wwan-watchdog.main.$1"
}

IFACE=$(cfg iface)
DEVICE=$(cfg device)
NETWORK=$(cfg network)
INTERVAL=$(cfg interval); [ -n "$INTERVAL" ] || INTERVAL=3
IP_GRACE=$(cfg ip_grace); [ -n "$IP_GRACE" ] || IP_GRACE=30
STALL_RESET=$(cfg stall_reset); [ -n "$STALL_RESET" ] || STALL_RESET=15
SOCKET_RECOVER=$(cfg socket_recover_cooldown); [ -n "$SOCKET_RECOVER" ] || SOCKET_RECOVER=30
QUIET_INTERVAL=$(cfg quiet_interval); [ -n "$QUIET_INTERVAL" ] || QUIET_INTERVAL=60
QUIET_STATUS=/var/run/ruijie-auth/status.json

log() {
	logger -t "$TAG" "$*"
}

first_managed_iface() {
	if command -v iw >/dev/null 2>&1; then
		iw dev 2>/dev/null | awk '/Interface/ { i = $2 } /type managed/ { print i; exit }'
		return
	fi
	for path in /sys/class/net/*-sta0; do
		[ -e "$path" ] || continue
		echo "${path##*/}"
		return
	done
}

sta_section() {
	uci -q show wireless 2>/dev/null |
		sed -n "s/^wireless\.\([^.=]*\)\.mode='sta'$/\1/p" | head -n 1
}

wpa_usable() {
	wpa_cli -i "$IFACE" status >/dev/null 2>&1
}

wpa_state() {
	wpa_cli -i "$IFACE" status 2>/dev/null | sed -n 's/^wpa_state=//p'
}

net_id() {
	[ -n "$SSID" ] || return 1
	wpa_cli -i "$IFACE" list_networks 2>/dev/null |
		awk -F'\t' -v ssid="$SSID" 'NR > 1 && $2 == ssid { print $1; exit }'
}

net_temp_disabled() {
	local id
	id=$1
	[ -n "$id" ] || return 1
	wpa_cli -i "$IFACE" list_networks 2>/dev/null |
		awk -v id="$id" '$1 == id && /TEMP-DISABLED/ { found = 1 } END { exit !found }'
}

has_ipv4() {
	ip -4 addr show dev "$IFACE" 2>/dev/null | grep -q "inet "
}

# ruijie-auth pauses inside its configured quiet window and publishes the
# state in status.json. A missing or unreadable file means "not paused" so a
# stopped daemon never parks the watchdog.
quiet_active() {
	[ -r "$QUIET_STATUS" ] || return 1
	grep -Eq '"state"[[:space:]]*:[[:space:]]*"paused"' "$QUIET_STATUS"
}

# One retry: clear a temp-disable left by a rejected EAP, drop the BSSID
# ignore list, then reconnect. ENABLE_NETWORK alone does not clear the
# temp-disable in this build; the DISABLE/ENABLE pair does.
poke() {
	local id
	id=$(net_id)
	if net_temp_disabled "$id"; then
		wpa_cli -i "$IFACE" disable_network "$id" >/dev/null 2>&1
		wpa_cli -i "$IFACE" enable_network "$id" >/dev/null 2>&1
	fi
	wpa_cli -i "$IFACE" bssid_ignore clear >/dev/null 2>&1
	wpa_cli -i "$IFACE" reconnect >/dev/null 2>&1 ||
		wpa_cli -i "$IFACE" reassociate >/dev/null 2>&1
}

SEC=$(sta_section)
[ -n "$DEVICE" ] || DEVICE=$(uci -q get "wireless.$SEC.device")
[ -n "$NETWORK" ] || NETWORK=$(uci -q get "wireless.$SEC.network")
SSID=$(uci -q get "wireless.$SEC.ssid")

attempts=0
ip_wait=0
stall=0
stall_pokes=0
last_state=""
last_recover=0

while :; do
	[ -n "$IFACE" ] || IFACE=$(first_managed_iface)
	if [ -z "$IFACE" ]; then
		[ "$last_state" != "waiting" ] && log "no STA interface yet; waiting"
		last_state="waiting"
		sleep "$INTERVAL"
		continue
	fi

	# The per-interface control socket can disappear while the interface keeps
	# running (seen after RECONFIGURE). Rebuild the interface if that happens.
	if ! wpa_usable; then
		now=$(date +%s)
		if [ $((now - last_recover)) -ge "$SOCKET_RECOVER" ]; then
			log "$IFACE control socket missing; bringing the interface back"
			ubus call "network.interface.$NETWORK" up >/dev/null 2>&1
			sleep 2
			wpa_usable || wifi up "$DEVICE" >/dev/null 2>&1
			last_recover=$now
			last_state=""
		fi
		sleep "$INTERVAL"
		continue
	fi

	state=$(wpa_state)

	case "$state" in
	COMPLETED)
		[ "$last_state" != "up" ] && log "$IFACE ($SSID) connected"
		last_state="up"
		attempts=0
		stall=0
		stall_pokes=0

		if has_ipv4; then
			ip_wait=0
		else
			ip_wait=$((ip_wait + INTERVAL))
			if [ "$ip_wait" -ge "$IP_GRACE" ]; then
				log "$IFACE associated but no IPv4 for ${ip_wait}s; bringing up $NETWORK"
				ubus call "network.interface.$NETWORK" up >/dev/null 2>&1
				ip_wait=0
			fi
		fi
		;;

	ASSOCIATING|ASSOCIATED|AUTHENTICATING|4WAY_HANDSHAKE|GROUP_HANDSHAKE)
		# Exchange in flight: leave it alone. PEAP may wait up to the
		# supplicant's 60s EAP timeout for a slow server answer; poking
		# here would restart the handshake every tick and never finish.
		ip_wait=0
		stall=$((stall + INTERVAL))
		if [ "$stall" -ge "$STALL_RESET" ]; then
			stall_pokes=$((stall_pokes + 1))
			if [ "$stall_pokes" -eq 1 ] || [ $((stall_pokes % 20)) -eq 0 ]; then
				log "$IFACE stuck in $state for ${stall}s; forcing a fresh association (#$stall_pokes)"
			fi
			wpa_cli -i "$IFACE" disconnect >/dev/null 2>&1
			poke
			stall=0
		fi
		;;

	*)
		ip_wait=0
		stall=0
		attempts=$((attempts + 1))
		poke

		if quiet_active; then
			if [ "$last_state" != "quiet" ]; then
				log "quiet window active; retrying every ${QUIET_INTERVAL}s"
			fi
			last_state="quiet"
			sleep "$QUIET_INTERVAL"
			continue
		fi

		if [ "$last_state" != "retry" ] || [ $((attempts % 20)) -eq 0 ]; then
			log "$IFACE ($SSID) not connected (wpa_state=${state:-unknown}); retry #$attempts"
		fi
		last_state="retry"
		;;
	esac

	sleep "$INTERVAL"
done
