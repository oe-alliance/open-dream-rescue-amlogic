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
wifi_valid_ssid 'Home Net' || { echo 'FAIL: valid ssid rejected' >&2; exit 1; }
wifi_valid_ssid "$(awk 'BEGIN{for(i=0;i<32;i++)printf "s"}')" || { echo 'FAIL: 32-character ssid rejected' >&2; exit 1; }
wifi_valid_psk 'password123' || { echo 'FAIL: valid password rejected' >&2; exit 1; }
wifi_valid_psk "$(awk 'BEGIN{for(i=0;i<63;i++)printf "p"}')" || { echo 'FAIL: 63-character password rejected' >&2; exit 1; }
# grep is line based, so the validator must not rely on it to see a newline.
newline=$(printf 'bad\nname'); tab=$(printf 'bad\tname')
for bad in '' "$newline" "$tab" 'S123456789012345678901234567890123'; do
  if wifi_valid_ssid "$bad"; then echo 'FAIL: invalid ssid accepted' >&2; exit 1; fi
done
psk_newline=$(printf 'pass\nword'); psk_tab=$(printf 'pass\tword')
for bad in '' short p123456 'p1234567890123456789012345678901234567890123456789012345678901234' "$psk_newline" "$psk_tab"; do
  if wifi_valid_psk "$bad"; then echo 'FAIL: invalid password accepted' >&2; exit 1; fi
done
wifi_config_sta "$work" 'Home "Net"' 'pass\word123'
grep -Fq 'ssid="Home \"Net\""' "$work/wpa_supplicant.conf"
grep -Fq 'psk="pass\\word123"' "$work/wpa_supplicant.conf"
grep -q 'key_mgmt=WPA-PSK' "$work/wpa_supplicant.conf"
[ "$(stat -c %a "$work/wpa_supplicant.conf")" = 600 ]
wifi_config_sta "$work" 'Home $(reboot)' 'literal;value'
grep -Fq 'ssid="Home $(reboot)"' "$work/wpa_supplicant.conf"
grep -Fq 'psk="literal;value"' "$work/wpa_supplicant.conf"
# The saved file is read back line by line; only a complete, valid pair counts.
printf 'ssid=Home Net\npsk=password123\n' > "$work/saved"
wifi_read_conf "$work/saved" || { echo 'FAIL: saved network rejected' >&2; exit 1; }
[ "$saved_ssid" = 'Home Net' ] && [ "$saved_psk" = password123 ] || { echo 'FAIL: saved network misread' >&2; exit 1; }
for content in 'ssid=\npsk=password123\n' 'ssid=Home\npsk=short\n' 'other\npsk=password123\n' \
  'ssid=bad\nname\npsk=password123\n' 'ssid=Home\npsk=password123\nextra\n'; do
  printf "$content" > "$work/saved"
  if wifi_read_conf "$work/saved"; then echo 'FAIL: invalid saved network accepted' >&2; exit 1; fi
  [ -z "$saved_ssid" ] && [ -z "$saved_psk" ] || { echo 'FAIL: invalid saved network leaked' >&2; exit 1; }
done
# TV scan list: printable four-field rows, strongest BSS per SSID, WPA2 only usable.
{
  printf 'bssid / frequency / signal level / flags / ssid\n'
  printf 'aa:bb:cc:dd:ee:01\t5180\t-45\t[WPA2-PSK-CCMP][ESS]\tHome Net\n'
  printf 'aa:bb:cc:dd:ee:02\t2412\t-70\t[WPA2-PSK-CCMP][ESS]\tHome Net\n'
  printf 'aa:bb:cc:dd:ee:03\t2412\t-60\t[WPA3-SAE-CCMP][ESS]\tWpa3Net\n'
  printf 'aa:bb:cc:dd:ee:04\t2412\t-80\t[WEP][ESS]\tOldNet\n'
  printf 'aa:bb:cc:dd:ee:05\t2412\t-55\t[ESS]\tOpenNet\n'
  printf 'aa:bb:cc:dd:ee:06\t2412\t-50\t[WPA2-PSK-CCMP][ESS]\t\n'
  printf 'aa:bb:cc:dd:ee:07\t2412\t-65\t[WPA-PSK-TKIP][ESS]\tTab\tName\n'
  printf 'aa:bb:cc:dd:ee:08\t2412\t-52\t[WPA2-PSK-CCMP][ESS]\tBad\001Name\n'
  printf 'aa:bb:cc:dd:ee:09\t2412\t-53\t[WPA2-PSK-CCMP][ESS]\t%s\n' "$(awk 'BEGIN{for(i=0;i<33;i++)printf "s"}')"
  printf 'not-a-scan-line\n'
} > "$work/scan"
wifi_scan_filter < "$work/scan" > "$work/scan.out"
grep -Fq -- "$(printf -- '-45\tWPA2\t1\tHome Net')" "$work/scan.out" || { echo 'FAIL: strongest SSID not kept' >&2; exit 1; }
[ "$(grep -c 'Home Net' "$work/scan.out")" -eq 1 ] || { echo 'FAIL: duplicate SSID kept' >&2; exit 1; }
grep -Fq -- "$(printf -- '-60\tWPA3\t0\tWpa3Net')" "$work/scan.out" || { echo 'FAIL: WPA3 not marked unsupported' >&2; exit 1; }
grep -Fq -- "$(printf -- '-80\tWEP\t0\tOldNet')" "$work/scan.out" || { echo 'FAIL: WEP not marked unsupported' >&2; exit 1; }
grep -Fq -- "$(printf -- '-55\tOpen\t0\tOpenNet')" "$work/scan.out" || { echo 'FAIL: open network not psk' >&2; exit 1; }
grep -Fq -- "$(printf -- '-65\tWPA2\t1\tTab')" "$work/scan.out" || { echo 'FAIL: tab-separated SSID not bounded' >&2; exit 1; }
grep -Fq -- "$(printf -- '-52\tWPA2\t1\tBadName')" "$work/scan.out" || { echo 'FAIL: control bytes not stripped' >&2; exit 1; }
if grep -q 'sssssssssssssssssssssssssssssssss' "$work/scan.out"; then echo 'FAIL: long SSID accepted' >&2; exit 1; fi
wifi_config_scan "$work"
grep -qx "ctrl_interface=$work/ctrl" "$work/wpa_supplicant.conf" || { echo 'FAIL: scan interface missing' >&2; exit 1; }
if grep -Eq '^(network=|psk=)' "$work/wpa_supplicant.conf"; then echo 'FAIL: scan config carries a network' >&2; exit 1; fi
[ "$(stat -c %a "$work/wpa_supplicant.conf")" = 600 ] || { echo 'FAIL: scan config permissions' >&2; exit 1; }
echo 'PASS: AP avoids overlapping LAN routes, WPA2 configuration and WLAN-only DHCP without a default route; client credentials are validated, quoted and read back strictly; TV scan list keeps the strongest WPA2 network'
