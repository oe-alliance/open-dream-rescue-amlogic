#!/bin/sh
printf 'Content-Type: text/plain; charset=utf-8\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n\r\n'
[ "${REQUEST_METHOD:-GET}" = GET ] || exit 0
echo 'ODR 1.2 live diagnostics (read-only)'
uname -a
cat /proc/cmdline
cat /proc/mounts
ip -4 addr show
cat /proc/modules
cat /etc/odr-access
[ ! -r /run/odr/wifi-status ] || cat /run/odr/wifi-status
[ ! -r /run/odr/wifi-scan ] || { echo '--- wifi-scan ---'; cat /run/odr/wifi-scan; }
for file in /run/odr-boot.log /run/odr-network.log /run/odr-wifi.log /run/odr-inputs.log /run/odr-ui.log /run/lighttpd-error.log /run/messages; do
  echo "$file"
  [ ! -r "$file" ] || tail -c 16384 "$file"
done
dmesg | tail -n 100
