#!/bin/sh
# Build one downloadable file. Keep the native writer out of the initramfs.
# Supply a Linux musl AArch64 CC and STRIP for production.
set -eu
src=$(CDPATH= cd "$(dirname "$0")" && pwd)
backend=$src/../backend
aosp=$src/../tools/aosp-mkbootimg
out=${1:?Supply output directory}
mkdir -p "$out"; out=$(CDPATH= cd "$out" && pwd)
: "${CC:=cc}" "${STRIP:=strip}"
set -- -Os -std=c99 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -DODR_IMAGE_INSTALLER -I"$backend" -I"$aosp/include"
"$CC" "$@" -Dmain=odr_image_nrf -c "$backend/nrf52.c" -o "$out/nrf.o"
"$CC" "$@" -static -Wl,--gc-sections "$src/install-helper.c" "$out/nrf.o" "$backend/slot-storage.c" "$backend/device-model.c" "$backend/firmware-boot.c" "$backend/layout-check.c" "$backend/kernel-image.c" "$backend/sha256.c" "$aosp/libmincrypt/sha.c" "$backend/rescue-update.c" "$backend/progress.c" -o "$out/odr-install-helper"
"$STRIP" "$out/odr-install-helper"
digest=$(sha256sum "$out/odr-install-helper"); digest=${digest%% *}
{
	sed '/^@HELPER_BASE64@$/,$d' "$src/install-odr.sh.in" | sed "s/@HELPER_SHA256@/$digest/g"
	base64 "$out/odr-install-helper"
	sed '1,/^@HELPER_BASE64@$/d' "$src/install-odr.sh.in"
} > "$out/install-odr.sh"
chmod 755 "$out/install-odr.sh"
