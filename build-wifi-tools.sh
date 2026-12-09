#!/bin/sh
# Small static AP userspace; all inputs are pinned and supplied offline.
set -eu
: "${ODR_WIFI_WORK:?}" "${ODR_WIFI_ARCHIVES:?}" "${ODR_MUSL:?}" "${ODR_REALGCC:?}" "${OE_COMPONENTS:?}"
source=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
mkdir -p "$ODR_WIFI_WORK"
test -z "$(ls -A "$ODR_WIFI_WORK")"
mkdir -p "$ODR_WIFI_WORK/log" "$ODR_WIFI_WORK/rootfs/usr/sbin" "$ODR_WIFI_WORK/rootfs/usr/share/licenses"
out="$ODR_WIFI_WORK/rootfs"
deps="$ODR_WIFI_WORK/deps"
log="$ODR_WIFI_WORK/log"
jobs=${ODR_JOBS:-4}
cd "$ODR_WIFI_ARCHIVES"
sha256sum -c "$source/wifi-tools.sha256" > "$log/archive-verification.txt"
export REALGCC="$ODR_REALGCC" CC="$ODR_MUSL/bin/musl-gcc"
cross="$OE_COMPONENTS/x86_64/binutils-cross-aarch64/usr/bin/aarch64-oe-linux/aarch64-oe-linux"
export AR="$cross-ar" RANLIB="$cross-ranlib" STRIP="$cross-strip"
export CFLAGS='-Os -ffunction-sections -fdata-sections'
export LDFLAGS='-static -no-pie -Wl,--gc-sections'
export PKG_CONFIG_LIBDIR="$deps/lib/pkgconfig" PKG_CONFIG_PATH=
tar -xf "$ODR_WIFI_ARCHIVES/libnl-3.12.0.tar.gz" -C "$ODR_WIFI_WORK"
cd "$ODR_WIFI_WORK/libnl-3.12.0"
./configure --host=aarch64-linux-musl --prefix="$deps" --disable-shared --enable-static --disable-cli --disable-pthreads > "$log/libnl.log" 2>&1
make -j"$jobs" >> "$log/libnl.log" 2>&1
make install >> "$log/libnl.log" 2>&1
cp COPYING "$out/usr/share/licenses/libnl.txt"
tar -xf "$ODR_WIFI_ARCHIVES/hostapd-2.12.1.tar.gz" -C "$ODR_WIFI_WORK"
cd "$ODR_WIFI_WORK/hostapd-2.12.1/hostapd"
cp "$source/files/hostapd-build.config" .config
CFLAGS="$CFLAGS -I$deps/include/libnl3" LDFLAGS="$LDFLAGS -L$deps/lib" \
  make -j"$jobs" hostapd hostapd_cli > "$log/hostapd.log" 2>&1
for tool in hostapd hostapd_cli; do
  "$STRIP" --strip-all -o "$out/usr/sbin/$tool" "$tool"
  "$cross-readelf" -h -l -d "$out/usr/sbin/$tool" > "$log/$tool.elf.txt"
  if grep -Eq 'INTERP|NEEDED' "$log/$tool.elf.txt"; then echo "Non-static: $tool" >&2; exit 1; fi
done
cp ../COPYING "$out/usr/share/licenses/hostapd.txt"
tar -xf "$ODR_WIFI_ARCHIVES/wpa_supplicant-2.12.1.tar.gz" -C "$ODR_WIFI_WORK"
cd "$ODR_WIFI_WORK/wpa_supplicant-2.12.1/wpa_supplicant"
cp "$source/files/wpa-supplicant-build.config" .config
CFLAGS="$CFLAGS -I$deps/include/libnl3" LDFLAGS="$LDFLAGS -L$deps/lib" \
  make -j"$jobs" wpa_supplicant wpa_cli > "$log/wpa_supplicant.log" 2>&1
for tool in wpa_supplicant wpa_cli; do
  "$STRIP" --strip-all -o "$out/usr/sbin/$tool" "$tool"
  "$cross-readelf" -h -l -d "$out/usr/sbin/$tool" > "$log/$tool.elf.txt"
  if grep -Eq 'INTERP|NEEDED' "$log/$tool.elf.txt"; then echo "Non-static: $tool" >&2; exit 1; fi
done
cp ../COPYING "$out/usr/share/licenses/wpa_supplicant.txt"
cp "$source/wifi-tools.sha256" "$ODR_WIFI_WORK/COMPLETE"
