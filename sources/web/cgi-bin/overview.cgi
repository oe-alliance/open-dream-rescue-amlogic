#!/bin/sh
if [ -z "${RESCUE_SYS_ROOT:-}${RESCUE_PROC_ROOT:-}" ] && [ -x /usr/sbin/odr-api ] && [ -f /etc/odr-rescue ]; then
  QUERY_STRING=action=overview
  export QUERY_STRING
  exec /usr/sbin/odr-api
fi
# Read-only development inventory. Never source librecovery or mount a slot.
# Alternate roots exist solely for file-based tests of this probe.
set -f
SYS_ROOT=${RESCUE_SYS_ROOT:-/sys}
PROC_ROOT=${RESCUE_PROC_ROOT:-/proc}
printf 'Content-Type: application/json; charset=utf-8\r\nCache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\n\r\n'
if [ "${REQUEST_METHOD:-GET}" != GET ]; then
  printf '{"error":"Method not supported"}\n'
  exit 0
fi
read_text() { [ ! -r "$1" ] || tr -d '\000\r\n' < "$1"; }
safe_text() { printf '%s' "$1" | LC_ALL=C tr -cd 'A-Za-z0-9 ._:/()-'; }
model=$(read_text "$PROC_ROOT/stb/info/model")
case "$model" in
  one|dreamone) model=dreamone; model_label='Dreambox One' ;;
  two|dreamtwo) model=dreamtwo; model_label='Dreambox Two' ;;
  *) model=unknown; model_label='Unknown device' ;;
esac
set +f
emmc=
sd=
for node in "$SYS_ROOT"/class/block/mmcblk*; do
  [ -r "$node/device/type" ] || continue
  case "$(read_text "$node/device/type")" in
    MMC) [ -n "$emmc" ] || emmc=$node ;;
    SD) [ -n "$sd" ] || sd=$node ;;
  esac
done
layout=unknown
if [ -n "$emmc" ]; then
  for node in "$emmc"p*; do
    [ -r "$node/uevent" ] || continue
    label=$(sed -n 's/^PARTNAME=//p' "$node/uevent")
    case "$label" in dreambox-rootfs*) layout=gpt ;; esac
  done
fi
root_id=
[ ! -r "$PROC_ROOT/self/mountinfo" ] || root_id=$(awk '$5=="/" {print $3; exit}' "$PROC_ROOT/self/mountinfo")
version=unknown
address='Running image'
if [ -r /etc/odr-live-root ]; then
  version=$(safe_text "$(read_text /etc/rescue-version)")
  address='ODR Rescue'
fi
printf '{"model":"%s","modelLabel":"%s","mode":"live-test","layout":"%s","version":"%s","address":"%s","readOnly":true,' "$model" "$model_label" "$layout" "$version" "$address"
printf '"firmware":{"bootloader":"Not yet identified","frontprocessor":"Not yet identified"},'
if [ -r /etc/odr-access ]; then
  printf '"access":{"user":"root","telnetPort":23,"ftpPort":21,"initialPasswordEmpty":true},'
fi
if [ -n "$sd" ]; then
  printf '"sd":{"present":true,"id":"%s","label":"SD card detected (%s)"},' "$(safe_text "${sd##*/}")" "$(safe_text "${sd##*/}")"
else
  printf '"sd":{"present":false,"id":null,"label":"No SD card"},'
fi
# No migration capability is advertised by the live read-only probe.
printf '"migration":{"maxSlots":0},"slots":['
if [ -n "$emmc" ]; then
  for node in "$emmc"p*; do
    [ -r "$node/partition" ] || continue
    number=$(read_text "$node/partition")
    case "$number" in ''|*[!0-9]*) continue ;; esac
    printf '%s %s\n' "$number" "$node"
  done | sort -n | while read -r partition node; do
    label=$(sed -n 's/^PARTNAME=//p' "$node/uevent")
    block_id=$(safe_text "$(read_text "$node/dev")")
    active=false
    [ -z "$root_id" ] || [ "$block_id" != "$root_id" ] || active=true
    case "$label" in
      dreambox-rootfs|dreambox-rootfs[0-9]*) ;;
      *) [ "$active" = true ] || continue ;;
    esac
    block=$(safe_text "${node##*/}")
    sectors=$(read_text "$node/size")
    case "$sectors" in ''|*[!0-9]*) sectors=0 ;; esac
    size=$(awk -v sectors="$sectors" 'BEGIN {printf "%.1f GiB",sectors*512/1073741824}')
    count=$((${count:-0}+1))
    [ "$count" -eq 1 ] || printf ','
    printf '{"id":"%s","targetId":"%s:%s","number":%s,"name":"%s","size":"%s","active":%s,"bootable":false,"readOnly":true}' "$block" "$block" "$block_id" "$count" "$(safe_text "${label:-Running image}")" "$size" "$active"
  done
fi
printf ']}\n'
