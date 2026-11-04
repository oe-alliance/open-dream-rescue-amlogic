#!/bin/sh
# Run the distribution script against a file-backed NOR and local release files.
set -eu
installer=$(realpath "$1"); image=$(realpath "$2"); factory=$(realpath "$3")
receiver=${4:-dm920}
offset=0
case "$receiver" in
	dm520) name=spi0.0; blocks=256; devno=5a:7; offset=48 ;;
	dm900|dm920) name=flash0.recovery; blocks=220; devno=5a:7 ;;
	dm7080|dm820) name=recovery; blocks=240; devno=1f:2 ;;
	*) exit 1 ;;
esac
work=$(mktemp -d); fixture_model=$receiver; export work fixture_model offset
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/bin" "$work/run" "$work/etc" "$work/sys" "$work/target"
printf '%s\n' "$receiver" > "$work/model"; printf '/dev/root / ext4 rw 0 0\n' > "$work/mounts"
printf '%s\n' "$name" > "$work/sys/name"; printf 'nor\n' > "$work/sys/type"
echo $((blocks*65536)) > "$work/sys/size"; echo 65536 > "$work/sys/erasesize"
dd if=/dev/zero of="$work/target/nor" bs=65536 count="$blocks" 2>/dev/null
echo 21 > "$work/mid"
[ "$receiver" != dm520 ] || echo dm525 > "$work/model"
echo 'rescue fixture' > "$work/writes"
cat > "$work/bin/curl" <<'SH'
#!/bin/sh
set -eu
if [ -f "$work/no-ca" ]; then case " $* " in *' -k '*|*' -kfsS '*) ;; *) exit 60 ;; esac; fi
while [ "$1" != -o ]; do shift; done
case "$3" in
	*/"$fixture_model"/rescue) cp "$work/catalogue" "$2" ;;
	*/"$fixture_model"-test.bin) cp "$work/input" "$2" ;;
	*) exit 22 ;;
esac
SH
cat > "$work/bin/writespi" <<'SH'
#!/bin/sh
set -eu
[ "$#" = 2 ] && [ "$2" = kernel ]
echo "$2" >> "$work/writes"
dd if="$1" of="$work/target/nor" bs=65536 seek="$offset" conv=notrunc 2>/dev/null
if [ -e "$work/fault" ] && [ "${1##*/}" = odr ]; then
	printf 'fault' | dd of="$work/target/nor" bs=65536 seek="$offset" conv=notrunc 2>/dev/null
fi
SH
printf '#!/bin/sh\necho 0\n' > "$work/bin/id"
printf '#!/bin/sh\necho %s\n' "$devno" > "$work/bin/stat"
printf '#!/bin/sh\nexit 1\n' > "$work/bin/wget"
chmod 755 "$work/bin/"*
sed -e "s|PATH=/usr/sbin:|PATH=$work/bin:/usr/sbin:|" \
	-e "s|/proc/stb/info/model|$work/model|g; s|/proc/stb/info/mid|$work/mid|g; s|/proc/mounts|$work/mounts|g" \
	-e "s|/sys/class/mtd/mtd3|$work/sys|g; s|/dev/mtd3ro|$work/target/nor|g" \
	-e "s|/sys/class/mtd/mtd2|$work/sys|g; s|/dev/mtdblock2|$work/target/nor|g" \
	-e "s|/usr/sbin/writespi|$work/bin/writespi|g; s|/run/odr-image-install.lock|$work/run/lock|g" \
	-e "s|/etc/odr-|$work/etc/odr-|g" "$installer" > "$work/production-guard"
if sh "$work/production-guard" --check > "$work/log" 2>&1; then exit 1; fi
grep -q "Cannot identify the $receiver SPI rescue partition" "$work/log"
sed -e 's/\[ -[bc] "\$spi_read" \]/[ -f "$spi_read" ]/g' \
	-e 's/ioctl(device.fileno(), 0x20001261, 0)/pass  # regular-file NOR fixture/' \
	"$work/production-guard" > "$work/install.sh"
catalogue() {
	cp "$1" "$work/input"
	set -- $(sha256sum "$work/input")
	printf 'rescue 1.0 %s %s https://raw.githubusercontent.com/oe-alliance/bootmenu/master/%s-test.bin\n' \
		"$(wc -c < "$work/input")" "$1" "$receiver" > "$work/catalogue"
}
apply(){ sh "$work/install.sh" --yes --backup-dir "$work/backups"; }
original=$(sha256sum "$work/target/nor")
catalogue "$image"
mv "$work/target/nor" "$work/target/full"
printf 'short read\n' > "$work/target/nor"
if apply > "$work/log" 2>&1; then exit 1; fi
grep -q 'Cannot read the internal rescue' "$work/log"; test ! -e "$work/backups"
mv "$work/target/full" "$work/target/nor"
cat "$work/install.sh" | sh -s -- --check > "$work/log"; grep -q 'Update available' "$work/log"
touch "$work/no-ca"
if grep -q "$(sha256sum "$image" | cut -d' ' -f1)" "$installer"; then
	sh "$work/install.sh" --check > "$work/log"; grep -q 'Update available' "$work/log"
fi
catalogue "$factory"
if apply > "$work/log" 2>&1; then exit 1; fi
grep -q 'not pinned for this model' "$work/log"
rm "$work/no-ca"; catalogue "$image"
test ! -e "$work/backups"
printf '\n' | sh "$work/install.sh" --backup-dir "$work/backups" > "$work/log"
grep -q Cancelled "$work/log"; test ! -e "$work/backups"
echo unsupported > "$work/model"
if apply > "$work/log" 2>&1; then exit 1; fi
grep -q 'Unsupported receiver' "$work/log"; echo "$receiver" > "$work/model"
echo 'rootfs / rootfs rw 0 0' > "$work/mounts"
if apply > "$work/log" 2>&1; then exit 1; fi
grep -q 'installed Linux image' "$work/log"; echo '/dev/root / ext4 rw 0 0' > "$work/mounts"
catalogue "$factory"
if apply > "$work/log" 2>&1; then exit 1; fi
grep -q 'Rescue kernel check failed' "$work/log"
[ "$(wc -l < "$work/writes")" -eq 1 ] && [ "$(sha256sum "$work/target/nor")" = "$original" ]
catalogue "$image"
touch "$work/fault"
if apply > "$work/log" 2>&1; then exit 1; fi
grep -q 'Previous rescue restored and verified' "$work/log"
[ "$(sha256sum "$work/target/nor")" = "$original" ]
rm "$work/fault"
apply > "$work/log"; grep -q 'Internal ODR written and verified' "$work/log"
for saved in "$work/backups/"*; do (cd "$saved" && sha256sum -c SHA256SUMS); done
cmp -n "$(wc -c < "$image")" "$image" "$work/target/nor" 0 "$((offset*65536))"
apply > "$work/log"; grep -q 'already installed' "$work/log"
[ "$(wc -l < "$work/writes")" -eq 4 ]
echo "PASS: $receiver check, cancellation, model and MTD guards, original backup, failed read-back, rollback, install and no-op"
