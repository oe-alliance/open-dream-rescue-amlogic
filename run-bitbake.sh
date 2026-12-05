#!/bin/sh
set -eu
: "${ODR_BUILD:?Set a new absolute standalone build directory}"
: "${BITBAKE_ROOT:?Set the existing BitBake source directory}"
: "${OE_COMPONENTS:?Set the current atv8.1 sysroots-components directory}"
: "${ODR_ARCHIVES:?Set the offline source-archive directory}"
ODR_SOURCE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
case "$ODR_BUILD" in /*) ;; *) exit 1 ;; esac
mkdir -p "$ODR_BUILD/conf"
test ! -e "$ODR_BUILD/conf/local.conf"
cat > "$ODR_BUILD/conf/local.conf" <<EOF
ODR_SOURCE = "$ODR_SOURCE"
OE_COMPONENTS = "$OE_COMPONENTS"
ODR_ARCHIVES = "$ODR_ARCHIVES"
ODR_MUSL_CACHE = "${ODR_MUSL_CACHE:-}"
ODR_TOOLS_CACHE = "${ODR_TOOLS_CACHE:-}"
ODR_TOOLS_ARCHIVES = "${ODR_TOOLS_ARCHIVES:-}"
ODR_WIFI_ARCHIVES = "${ODR_WIFI_ARCHIVES:-${ODR_TOOLS_ARCHIVES:-}}"
ODR_WIFI_CACHE = "${ODR_WIFI_CACHE:-}"
ODR_JOBS = "${ODR_JOBS:-4}"
EOF
export BBPATH="$ODR_BUILD:$ODR_SOURCE"
export PATH="$BITBAKE_ROOT/bin:/usr/bin:/bin"
cd "$ODR_BUILD"
exec bitbake odr-rescue
