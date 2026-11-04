#!/bin/sh
# ODR-owned script. Nothing from the installed image is executed or sourced.
set -eu
model=$1
part=$2
case "$model" in one|two) ;; *) exit 1;; esac
for d in root/boot root/etc; do test -d "$d" && test ! -L "$d" || exit 1; done
# Make new regular files before replacing entries; never follow an archive's
# links when writing. The parent is an exclusive, private temporary mount.
replace() {
  dest=$1
  test ! -d "$dest" || return 1
  temp=$(mktemp "${dest%/*}/.odr-XXXXXX") || return 1
  cat "$2" > "$temp" && chmod 644 "$temp" && mv -f "$temp" "$dest"
}
replace root/boot/kernel.img kernel.img
replace "root/boot/dream$model.dtb" system.dtb
old=root/etc/fstab
if test -e "$old" || test -L "$old"; then
  test -f "$old" && test ! -L "$old" || exit 1
  awk -v root="$part" '
    /^ *#/ || NF < 2 {print;next}
    $2 == "/" {if (!done++) print root, "/", "ext4", "defaults", "0", "1";next}
    $1 ~ /^\/dev\// || $1 ~ /^(PART)?(UUID|LABEL)=/ {next}
    {print}
    END {if (!done) print root, "/", "ext4", "defaults", "0", "1"}
  ' "$old" > fstab.new
else
  printf '%s / ext4 defaults 0 1\n' "$part" > fstab.new
fi
replace "$old" fstab.new
rm fstab.new
