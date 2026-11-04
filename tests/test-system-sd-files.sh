#!/bin/sh
# Usage: sh test-system-sd-files.sh SOURCE HOST_BACKEND STATIC_ROOT QEMU
# Uses only new regular files. No block device, loop setup or root required.
set -eu
src=$1; host=$2; root=$3; q=$4
work=$(mktemp -d); trap 'rm -rf "$work"' EXIT; cd "$work"
cc -Wall -Wextra -Werror -I"$src/backend" "$src/tests/system-sd-files.c" "$src/backend/system-layout.c" -o fixture
for m in one two; do
  mkdir "$m"; cd "$m"
  first=$(../fixture "$src/vendor/dream$m/fip.bin" "$src/vendor/dream$m.dtb" "$m")
  "$host/odr-kernel-pack" --pack "$src/vendor/kernel.gz" system.dtb "$m" PARTUUID=12345678-05 kernel.img
  "$host/odr-boot-slot" --check-image kernel.img "$m" PARTUUID=12345678-05
  if "$host/odr-boot-slot" --check-image kernel.img "$m" /dev/mmcblk0p5; then exit 1; fi
  mkfs.fat -C -F16 -n DREAMBOOT boot.fat 81920 >/dev/null
  for spec in autoexec.img:autoexec.img system.dtb:dtb5.dtb kernel.img:kernel5.img "$src/vendor/dream$m/u-boot.bin:u-boot.bin"; do
    "$q" "$root/usr/bin/mcopy" -i boot.fat "${spec%:*}" "::${spec#*:}"
  done
  dd if=boot.fat of=system.img bs=1M seek=4 conv=notrunc status=none
  "$q" "$root/usr/bin/mcopy" -i system.img@@4194304 ::kernel5.img readback
  cmp kernel.img readback
  cmp -i 512:512 -n 4193792 system.img "$src/vendor/dream$m/fip.bin"
  sfdisk -d system.img > layout
  grep -q 'label-id: 0x12345678' layout
  grep -q 'system.img5.*start= *'"$first" layout
  grep -q 'system.img6' layout
  mkdir -p root/boot root/etc; printf '/dev/mmcblk0p5 / ext4 defaults 0 1\n/dev/mmcblk0p4 /data ext4 defaults 0 2\nproc /proc proc defaults 0 0\n' > root/etc/fstab
  sh "$src/files/system-root.sh" "$m" PARTUUID=12345678-05
  ! grep -q mmcblk root/etc/fstab || exit 1
  grep -q '^PARTUUID=12345678-05 / ' root/etc/fstab
  grep -q '^proc /proc' root/etc/fstab
  cmp root/boot/kernel.img kernel.img; cmp "root/boot/dream$m.dtb" system.dtb
  cd ..
done
echo 'PASS file-only System SD: both signed prefixes, MBR/EBRs, FAT readback, model kernel / PARTUUID, installed fstab and DTB'
