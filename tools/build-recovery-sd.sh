#!/bin/sh
set -eu
root=$1 out=$2 qemu=$3
tools="$ODR_WORK/sd-tools"
mkdir -p "$tools/usr/sbin" "$tools/usr/bin"
# Use exactly the packaged static ARM programs for FAT construction/checking.
for name in usr/sbin/mkfs.fat usr/sbin/fsck.fat usr/bin/mcopy; do
  printf '#!/bin/sh\nexec "%s" "%s/%s" "$@"\n' "$qemu" "$root" "$name" > "$tools/$name"
  chmod 755 "$tools/$name"
done
cc -O2 -std=c99 -Wall -Wextra -Werror -DODR_SD_TOOLS="\"$tools\"" \
  -I"$ODR_SOURCE/tools/aosp-mkbootimg/include" \
  "$ODR_SOURCE/backend/sd-card.c" "$ODR_SOURCE/backend/device-model.c" \
  "$ODR_SOURCE/backend/firmware-boot.c" "$ODR_SOURCE/backend/sha256.c" \
  "$ODR_SOURCE/backend/kernel-image.c" "$ODR_SOURCE/tools/aosp-mkbootimg/libmincrypt/sha.c" \
  -o "$ODR_WORK/sd-builder"
for model in one two; do
  payload="$out/odr-recovery-1.2-dream$model.bootimg"
  "$ODR_WORK/sd-builder" --prepare-recovery "$out/odr-rescue-1.2-dream$model.bootimg" "$model" "$payload"
  "$ODR_WORK/sd-builder" --image "$model" recovery "$payload" "$ODR_SOURCE/vendor" "$out/odr-recovery-1.2-dream$model.sdimg"
done
sh "$ODR_SOURCE/tools/test-boot-profile.sh" "$root/usr/sbin/odr-boot-profile"
