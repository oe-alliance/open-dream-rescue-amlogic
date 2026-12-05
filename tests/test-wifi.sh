#!/bin/sh
set -eu
source=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
. "$source/files/odr-wifi-lib.sh"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT HUP INT TERM
printf 'Iface Destination Gateway Flags RefCnt Use Metric Mask\neth0 00000000 0100A8C0 0003 0 0 0 00000000\neth0 0000A8C0 00000000 0001 0 0 0 00FFFFFF\n' > "$work/routes"
[ "$(wifi_subnet "$work/routes")" = 192.168.4 ]
printf 'eth0 0004A8C0 00000000 0001 0 0 0 00FFFFFF\n' >> "$work/routes"
[ "$(wifi_subnet "$work/routes")" = 192.168.8 ]
printf 'eth0 0000A8C0 00000000 0001 0 0 0 0000FFFF\n' >> "$work/routes"
[ "$(wifi_subnet "$work/routes")" = 172.23.1 ]
printf 'eth0 000010AC 00000000 0001 0 0 0 0000F0FF\n' >> "$work/routes"
[ "$(wifi_subnet "$work/routes")" = 10.42.0 ]
printf 'eth0 0000000A 00000000 0001 0 0 0 000000FF\n' >> "$work/routes"
if wifi_subnet "$work/routes"; then echo 'FAIL: overlapping AP subnet accepted' >&2; exit 1; fi
printf 'Iface Destination Gateway Flags RefCnt Use Metric Mask\nwlan0 0004A8C0 00000000 0001 0 0 0 00FFFFFF\n' > "$work/routes"
[ "$(wifi_subnet "$work/routes")" = 192.168.4 ]
wifi_config "$work" ODR-Two-123ABC abcdef012345 192.168.4
grep -qx 'interface=wlan0' "$work/hostapd.conf"
grep -qx 'wpa=2' "$work/hostapd.conf"
grep -qx 'rsn_pairwise=CCMP' "$work/hostapd.conf"
grep -qx 'wpa_passphrase=abcdef012345' "$work/hostapd.conf"
grep -qx 'interface wlan0' "$work/udhcpd.conf"
grep -qx 'start 192.168.4.20' "$work/udhcpd.conf"
! grep -Eq '^(bridge=|opt (router|dns) )' "$work/hostapd.conf" "$work/udhcpd.conf"
echo 'PASS: AP avoids overlapping LAN routes, WPA2 configuration and WLAN-only DHCP without a default route'
