#!/bin/sh
# ODR 1.2 offline ARM64/musl build. No target hardware or installed image access.
set -eu
: "${ODR_SOURCE:?}" "${ODR_WORK:?}" "${ODR_ARCHIVES:?}" "${OE_COMPONENTS:?}"
case "$ODR_WORK" in /*) ;; *) exit 1 ;; esac
mkdir -p "$ODR_WORK"
test -z "$(ls -A "$ODR_WORK")"
export LC_ALL=C SOURCE_DATE_EPOCH=1793491200
jobs=${ODR_JOBS:-4}
mkdir "$ODR_WORK/out" "$ODR_WORK/cross-bin" "$ODR_WORK/rootfs"
out="$ODR_WORK/out"
root="$ODR_WORK/rootfs"
cd "$ODR_SOURCE"
sha256sum -c inputs.sha256 > "$out/inputs-verified.log"
cp inputs.sha256 "$out/source-inputs.sha256"
cat > "$out/archive-inputs.sha256" <<EOF
3311dff32e746499f4df0d5df04d7eb396382d7e108bb9250e7b519b837043a4  $ODR_ARCHIVES/busybox-1.37.0.tar.bz2
18de51b393bac4a6827879e1a7ff377c169e414bae92cd245091d80fc2601d13  $ODR_ARCHIVES/lighttpd-1.4.85.tar.xz
a9a118bbe84d8764da0ea0d28b3ab3fae8477fc7e4085d90102b8596fc7c75e4  $ODR_ARCHIVES/musl-1.2.5.tar.gz
EOF
sha256sum -c "$out/archive-inputs.sha256"
odr_cc="$OE_COMPONENTS/x86_64/gcc-cross-aarch64/usr/bin/aarch64-oe-linux/aarch64-oe-linux-gcc"
odr_bin="$OE_COMPONENTS/x86_64/binutils-cross-aarch64/usr/bin/aarch64-oe-linux"
odr_version=$("$odr_cc" -dumpversion)
odr_runtime="$OE_COMPONENTS/aarch64/libgcc/usr/lib/aarch64-oe-linux/$odr_version"
ln -s "$odr_bin/aarch64-oe-linux-as" "$ODR_WORK/cross-bin/as"
ln -s "$odr_bin/aarch64-oe-linux-ld" "$ODR_WORK/cross-bin/ld"
printf '#!/bin/sh\nexec "%s" "-B%s/cross-bin/" "-B%s/" -fno-link-libatomic "$@"\n' "$odr_cc" "$ODR_WORK" "$odr_runtime" > "$ODR_WORK/cross-cc"
chmod 755 "$ODR_WORK/cross-cc"
export REALGCC="$ODR_WORK/cross-cc" AR="$odr_bin/aarch64-oe-linux-ar" RANLIB="$odr_bin/aarch64-oe-linux-ranlib"
if [ -n "${ODR_MUSL_CACHE:-}" ]; then
  musl="$ODR_MUSL_CACHE"
  test -x "$musl/bin/musl-gcc"
  sha256sum "$musl/lib/libc.a" > "$out/musl-cache.sha256"
else
  tar -xf "$ODR_ARCHIVES/musl-1.2.5.tar.gz" -C "$ODR_WORK"
  cd "$ODR_WORK/musl-1.2.5"
  ./configure --target=aarch64 --prefix="$ODR_WORK/musl" --disable-shared --enable-wrapper=gcc CC="$REALGCC" CFLAGS='-Os -march=armv8-a -ffunction-sections -fdata-sections' > "$out/musl-build.log" 2>&1
  make -j"$jobs" >> "$out/musl-build.log" 2>&1
  make install >> "$out/musl-build.log" 2>&1
  musl="$ODR_WORK/musl"
  cp -a "$OE_COMPONENTS/aarch64/linux-libc-headers/usr/include/." "$musl/include/"
  for header in "$musl/include/asm/"*-64.h; do cp "$header" "${header%-64.h}.h"; done
fi
cc="$musl/bin/musl-gcc"
qemu="$OE_COMPONENTS/x86_64/qemu-native/usr/bin/qemu-aarch64"
strip="$odr_bin/aarch64-oe-linux-strip"
readelf="$odr_bin/aarch64-oe-linux-readelf"
test -x "$qemu"

echo 'Building static BusyBox 1.37.0'
tar -xf "$ODR_ARCHIVES/busybox-1.37.0.tar.bz2" -C "$ODR_WORK"
cd "$ODR_WORK/busybox-1.37.0"
make HOSTCC=gcc allnoconfig > "$out/busybox-build.log" 2>&1
while IFS= read -r setting; do
  key=${setting%%=*}
  sed -i "/^$key=/d; /^# $key is not set/d" .config
  printf '%s\n' "$setting" >> .config
done < "$ODR_SOURCE/busybox.fragment"
yes '' | make HOSTCC=gcc oldconfig >> "$out/busybox-build.log" 2>&1
make -j"$jobs" ARCH=arm64 HOSTCC=gcc CC="$cc" CROSS_COMPILE="$odr_bin/aarch64-oe-linux-" EXTRA_CFLAGS='-Os -std=gnu99' CONFIG_PREFIX="$root" >> "$out/busybox-build.log" 2>&1
make ARCH=arm64 HOSTCC=gcc CC="$cc" CROSS_COMPILE="$odr_bin/aarch64-oe-linux-" CONFIG_PREFIX="$root" install >> "$out/busybox-build.log" 2>&1
cp .config "$out/busybox.config"
for feature in FEATURE_DEVPTS FEATURE_TELNETD_STANDALONE FEATURE_FTPD_AUTHENTICATION FEATURE_FTPD_WRITE USE_BB_CRYPT_SHA NTPD UDHCPD OD; do
  grep -qx "CONFIG_${feature}=y" "$out/busybox.config"
done
"$qemu" "$root/bin/busybox" --list > "$out/busybox-applets.txt"
for app in ash sh init mount umount mdev insmod ip ifconfig route udhcpc ntpd awk grep sed head tail sort tr readlink telnetd tcpsvd ftpd login passwd chpasswd syslogd; do grep -qx "$app" "$out/busybox-applets.txt"; done
grep -qx '# CONFIG_FEATURE_NTPD_SERVER is not set' "$out/busybox.config"

echo 'Building static lighttpd 1.4.85 with built-in modules'
tar -xf "$ODR_ARCHIVES/lighttpd-1.4.85.tar.xz" -C "$ODR_WORK"
cd "$ODR_WORK/lighttpd-1.4.85"
cp "$ODR_SOURCE/files/lighttpd-plugin-static.h" src/plugin-static.h
autoreconf -fi > "$out/lighttpd-build.log" 2>&1
LIGHTTPD_STATIC=yes CC="$cc" CC_FOR_BUILD=gcc CFLAGS='-Os -ffunction-sections -fdata-sections' LDFLAGS='-static -Wl,--gc-sections' \
  ./configure --host=aarch64-linux-musl --prefix=/usr --disable-shared --enable-static \
  --without-pcre --without-pcre2 --without-zlib --without-bzip2 --without-zstd --without-brotli --without-libdeflate \
  --without-openssl --without-wolfssl --without-mbedtls --without-nettle --without-gnutls --without-nss \
  --without-attr --without-lua --without-mysql --without-pgsql --without-dbi --without-ldap --without-sasl \
  --without-pam --without-krb5 --without-libunwind --without-fam --without-webdav-props --without-webdav-locks \
  --without-xxhash --without-maxminddb >> "$out/lighttpd-build.log" 2>&1
make -C src parsers versionstamp >> "$out/lighttpd-build.log" 2>&1
make -j"$jobs" -C src lighttpd LDFLAGS='-all-static -Wl,--gc-sections' >> "$out/lighttpd-build.log" 2>&1
mkdir -p "$root/usr/sbin"
"$cc" -D_DEFAULT_SOURCE -Os -static "$ODR_SOURCE/sources/dream/to-the-rescue.c" "$ODR_SOURCE/sources/dream/io.c" -o "$root/usr/sbin/to-the-rescue"
"$strip" --strip-all "$root/usr/sbin/to-the-rescue"
mkdir -p "$root/usr/share/licenses"
sed -n '1,/^ \*\//p' "$ODR_SOURCE/sources/dream/to-the-rescue.c" > "$root/usr/share/licenses/to-the-rescue.txt"
"$strip" --strip-all -o "$root/usr/sbin/lighttpd" src/lighttpd
"$qemu" "$root/usr/sbin/lighttpd" -V > "$out/lighttpd-features.txt"
"$readelf" -Ws src/lighttpd | grep -E 'mod_(cgi|indexfile|staticfile|dirlisting)_plugin_init' > "$out/lighttpd-builtin-modules.txt"
for module in cgi indexfile staticfile dirlisting; do grep -q "mod_${module}_plugin_init" "$out/lighttpd-builtin-modules.txt"; done

echo 'Building ODR UI 1.2 and running native/ARM64 regression tests'
cp -a "$ODR_SOURCE/sources/ui" "$ODR_WORK/ui"
cp -a "$ODR_SOURCE/sources/ui" "$ODR_WORK/ui-host"
cd "$ODR_WORK/ui-host"
make CC=gcc PKG_CONFIG=true STATIC=0 TEST_CFLAGS='-O1 -g -std=c99 -Wall -Wextra -Werror' SANITIZE_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer' tests/test-odr > "$out/ui-host-build.log" 2>&1
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 ./tests/test-odr > "$out/ui-host-tests.log" 2>&1
cd "$ODR_WORK/ui"
make CC="$cc" PKG_CONFIG=true STATIC=1 recovery-ui-odr tests/test-odr > "$out/ui-build.log" 2>&1
"$qemu" ./tests/test-odr > "$out/ui-arm64-tests.log" 2>&1
mkdir -p "$root/usr/bin"
"$strip" --strip-all -o "$root/usr/bin/recovery-ui-odr" recovery-ui-odr
cp "$ODR_SOURCE/sources/ui/fonts/LICENSE" "$root/usr/share/licenses/Roboto-Apache-2.0.txt"
"$qemu" "$root/usr/bin/recovery-ui-odr" --version > "$out/ui-version.txt"
"$qemu" "$root/usr/bin/recovery-ui-odr" --preview "$out/odr-1.2-demo.ppm" --demo > "$out/ui-render.log"

if [ -n "${ODR_TOOLS_CACHE:-}" ]; then
  tools="$ODR_TOOLS_CACHE"
  test -s "$tools/COMPLETE"
else
  tools="$ODR_WORK/recovery-tools"
  ODR_TOOLS_WORK="$tools" ODR_MUSL="$musl" ODR_REALGCC="$REALGCC" \
    sh "$ODR_SOURCE/build-recovery-tools.sh"
fi
cp -a "$tools/rootfs/." "$root/"
find "$tools/rootfs" -type f -exec sha256sum {} \; > "$out/recovery-tools-inputs.sha256"

if [ -n "${ODR_WIFI_CACHE:-}" ]; then
  wifi="$ODR_WIFI_CACHE"
  cmp "$ODR_SOURCE/wifi-tools.sha256" "$wifi/COMPLETE"
else
  wifi="$ODR_WORK/wifi-tools"
  ODR_WIFI_WORK="$wifi" ODR_WIFI_ARCHIVES="${ODR_WIFI_ARCHIVES:-$ODR_TOOLS_ARCHIVES}" \
    ODR_MUSL="$musl" ODR_REALGCC="$REALGCC" sh "$ODR_SOURCE/build-wifi-tools.sh"
fi
cp -a "$wifi/rootfs/." "$root/"
find "$wifi/rootfs" -type f -exec sha256sum {} \; > "$out/wifi-tools-inputs.sha256"
sh "$ODR_SOURCE/tests/test-wifi.sh" > "$out/wifi-host-tests.log"

echo 'Assembling the RAM root filesystem'
echo 'Building the recovery backend and running regression tests'
cp -a "$ODR_SOURCE/backend" "$ODR_WORK/backend-host"
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 make -C "$ODR_WORK/backend-host" CC=gcc AOSP="$ODR_SOURCE/tools/aosp-mkbootimg" UI="$ODR_SOURCE/sources/ui" \
  CFLAGS='-O1 -g -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer' LDFLAGS= ARCHIVE_CFLAGS="-I$tools/deps/include" ARCHIVE_LIBS="${ODR_HOST_ARCHIVE_LIBS:--l:libarchive.so.13}" all check > "$out/backend-host-tests.log" 2>&1
make -C "$ODR_WORK/backend-host" CC=gcc AOSP="$ODR_SOURCE/tools/aosp-mkbootimg" CFLAGS='-O1 -g -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer' LDFLAGS= test-legacy >> "$out/backend-host-tests.log" 2>&1
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 "$ODR_WORK/backend-host/test-legacy" "$ODR_SOURCE/vendor" "$ODR_SOURCE/backend/fixtures/uboot-dreamtwo-known-old.bin" >> "$out/backend-host-tests.log" 2>&1
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 sh "$ODR_SOURCE/backend/test-backup.sh" "$ODR_WORK/backend-host/odr-backup" "$ODR_WORK/backend-host" > "$out/backup-host-tests.log" 2>&1
cp -a "$ODR_SOURCE/backend" "$ODR_WORK/backend-arm64"
make -C "$ODR_WORK/backend-arm64" CC="$cc" AOSP="$ODR_SOURCE/tools/aosp-mkbootimg" UI="$ODR_SOURCE/sources/ui" \
  ARCHIVE_CFLAGS="-I$tools/deps/include" ARCHIVE_LIBS="-L$tools/deps/lib -larchive -llzma -lbz2 -lz -lm" all test-legacy test-device-identity test-network test-bootconfig test-kernel-image test-ota test-firmware test-firmware-boot test-nrf52 test-backup-name > "$out/backend-build.log" 2>&1
"$qemu" "$ODR_WORK/backend-arm64/test-bootconfig" > "$out/backend-arm64-tests.log"
make -C "$ODR_WORK/backend-arm64" CC="$cc" test-system-layout >> "$out/backend-build.log"
"$qemu" "$ODR_WORK/backend-arm64/test-system-layout" "$ODR_SOURCE/vendor" >> "$out/backend-arm64-tests.log"
"$qemu" "$ODR_WORK/backend-arm64/test-legacy" "$ODR_SOURCE/vendor" "$ODR_SOURCE/backend/fixtures/uboot-dreamtwo-known-old.bin" >> "$out/backend-arm64-tests.log"
"$qemu" "$ODR_WORK/backend-arm64/test-kernel-image" >> "$out/backend-arm64-tests.log"
"$qemu" "$ODR_WORK/backend-arm64/test-ota" >> "$out/backend-arm64-tests.log"
"$qemu" "$ODR_WORK/backend-arm64/test-firmware" >> "$out/backend-arm64-tests.log"
"$qemu" "$ODR_WORK/backend-arm64/test-nrf52" >> "$out/backend-arm64-tests.log"
"$qemu" "$ODR_WORK/backend-arm64/test-device-identity" >> "$out/backend-arm64-tests.log"
"$qemu" "$ODR_WORK/backend-arm64/test-network" >> "$out/backend-arm64-tests.log"
"$qemu" "$ODR_WORK/backend-arm64/test-backup-name" >> "$out/backend-arm64-tests.log"
"$qemu" "$ODR_WORK/backend-arm64/test-firmware-boot" "$ODR_SOURCE/vendor/dreamone/u-boot.bin" "$ODR_SOURCE/vendor/dreamtwo/u-boot.bin" "$ODR_SOURCE/backend/fixtures/uboot-dreamtwo-known-old.bin" >> "$out/backend-arm64-tests.log"
mkdir -p "$root/usr/sbin"
for helper in odr-device-identity odr-network odr-boot-slot odr-sd-card odr-system-sd odr-api odr-image-archive odr-kernel-pack odr-image-install odr-backup odr-firmware-boot odr-nrf52 odr-gpt odr-screenshot odr-menu-edit odr-library odr-restore odr-history; do
  "$strip" --strip-all -o "$root/usr/sbin/$helper" "$ODR_WORK/backend-arm64/$helper"
done
mkdir -p "$root/etc/init.d" "$root/etc/lighttpd" "$root/dev" "$root/proc" "$root/sys" "$root/run" "$root/tmp" "$root/var/log" "$root/data" "$root/mnt" "$root/root" "$root/usr/share/odr-web/cgi-bin" "$root/usr/share/licenses"
cp "$ODR_SOURCE/files/init" "$root/init"
cp "$ODR_SOURCE/files/inittab" "$root/etc/inittab"
cp "$ODR_SOURCE/files/odr-boot" "$root/etc/init.d/odr-boot"
cp "$ODR_SOURCE/files/odr-boot-profile" "$root/usr/sbin/odr-boot-profile"
cp "$ODR_SOURCE/files/odr-cache-recovery" "$root/usr/sbin/odr-cache-recovery"
chmod 755 "$root/usr/sbin/odr-boot-profile" "$root/usr/sbin/odr-cache-recovery"
cp "$ODR_SOURCE/files/odr-start-ui" "$root/usr/sbin/odr-start-ui"
cp "$ODR_SOURCE/files/odr-read-identity" "$root/usr/sbin/odr-read-identity"
cp "$ODR_SOURCE/files/odr-timesync" "$root/usr/sbin/odr-timesync"
cp "$ODR_SOURCE/files/odr-wifi" "$root/usr/sbin/odr-wifi"
cp "$ODR_SOURCE/files/odr-telnetd" "$root/usr/sbin/odr-telnetd"
cp "$ODR_SOURCE/files/odr-ftpd" "$root/usr/sbin/odr-ftpd"
chmod 755 "$root/usr/sbin/odr-wifi" "$root/usr/sbin/odr-telnetd" "$root/usr/sbin/odr-ftpd"
cp "$ODR_SOURCE/files/udhcpc.script" "$root/etc/udhcpc.script"
cp "$ODR_SOURCE/files/udhcpc-wlan.script" "$root/etc/udhcpc-wlan.script"
cp "$ODR_SOURCE/files/zcip.script" "$root/etc/zcip.script"
cp "$ODR_SOURCE/files/lighttpd.conf" "$root/etc/lighttpd/lighttpd.conf"
cp "$ODR_SOURCE/files/odr-ota-base" "$root/etc/odr-ota-base"
mkdir -p "$root/usr/share/odr"
cp "$ODR_SOURCE/files/system-root.sh" "$root/usr/share/odr/system-root.sh"
cp "$ODR_SOURCE/files/odr-wifi-lib.sh" "$root/usr/share/odr/wifi-lib.sh"
mkdir -p "$root/etc/ssl/certs"
certificates="$OE_COMPONENTS/all/ca-certificates/usr/share/ca-certificates/mozilla"
sha256sum "$certificates/"*.crt > "$out/ca-certificate-inputs.sha256"
for certificate in "$certificates/"*.crt; do
  test -s "$certificate"
  cat "$certificate"
  printf '\n'
done > "$root/etc/ssl/certs/ca-certificates.crt"
test -s "$root/etc/ssl/certs/ca-certificates.crt"
cp -a "$ODR_SOURCE/sources/web/." "$root/usr/share/odr-web/"
# A rescue update can keep the same URL/version for years. Content hashes avoid
# mixed cached assets, including after the receiver clock has been corrected.
for module in model progress demo qrcode; do
  web_hash=$(sha256sum "$root/usr/share/odr-web/$module.mjs" | cut -c1-16)
  sed -i "s@'./$module.mjs'@'./$module.mjs?v=$web_hash'@g" "$root/usr/share/odr-web/app.mjs"
done
for asset in styles.css app.mjs; do
  web_hash=$(sha256sum "$root/usr/share/odr-web/$asset" | cut -c1-16)
  sed -i "s@\"$asset\"@\"$asset?v=$web_hash\"@g" "$root/usr/share/odr-web/index.html"
done
cp "$ODR_SOURCE/files/diagnostics.cgi" "$root/usr/share/odr-web/cgi-bin/diagnostics.cgi"
cp "$ODR_SOURCE/files/api.cgi" "$root/usr/share/odr-web/cgi-bin/api.cgi"
printf '1.2\n' > "$root/etc/rescue-version"
printf 'ODR RAM root filesystem\n' > "$root/etc/odr-live-root"
printf 'ODR standalone recovery\n' > "$root/etc/odr-rescue"
mkdir -p "$root/usr/share/odr/vendor"
for model in dreamone dreamtwo; do
  cp "$ODR_SOURCE/vendor/$model.dtb" "$root/usr/share/odr/vendor/"
  cp -a "$ODR_SOURCE/vendor/$model" "$root/usr/share/odr/vendor/"
done
# Match the supplied GB rescue: root login initially has an empty password.
# passwd/chpasswd can set a password in the running RAM rescue.
printf 'root::0:0:root:/root:/bin/sh\n' > "$root/etc/passwd"
printf 'root:x:0:\n' > "$root/etc/group"
printf '/bin/sh\n/bin/ash\n' > "$root/etc/shells"
cp "$ODR_SOURCE/files/motd" "$root/etc/motd"
printf 'ODR - Open Dream Rescue 1.0\n\n' > "$root/etc/issue"
printf 'Telnet :23 | FTP :21 | root | initially no password | hotspot mode only\n' > "$root/etc/odr-access"
printf '127.0.0.1 localhost odr\n' > "$root/etc/hosts"
printf 'rootfs / rootfs defaults 0 0\n' > "$root/etc/fstab"
printf 'export PATH=/sbin:/bin:/usr/sbin:/usr/bin\nexport HOME=/root\nexport TERM=linux\n' > "$root/etc/profile"
: > "$root/etc/resolv.conf"
chmod 755 "$root/usr/sbin/odr-read-identity" "$root/init" "$root/etc/init.d/odr-boot" "$root/usr/sbin/odr-start-ui" "$root/usr/sbin/odr-timesync" "$root/etc/udhcpc.script" "$root/etc/udhcpc-wlan.script" "$root/etc/zcip.script" "$root/usr/share/odr-web/cgi-bin/"*.cgi
chmod 1777 "$root/tmp"
cp -a "$ODR_SOURCE/vendor/lib/." "$root/lib/"
cp -a "$ODR_SOURCE/vendor/etc/." "$root/etc/"
cp "$ODR_WORK/busybox-1.37.0/LICENSE" "$root/usr/share/licenses/BusyBox-GPL-2.0.txt"
cp "$ODR_WORK/lighttpd-1.4.85/COPYING" "$root/usr/share/licenses/lighttpd-BSD.txt"
tar -xOf "$ODR_ARCHIVES/musl-1.2.5.tar.gz" musl-1.2.5/COPYRIGHT > "$root/usr/share/licenses/musl-COPYRIGHT.txt"
cp -a "$ODR_SOURCE/sources/ui/licenses/." "$root/usr/share/licenses/"
cp "$ODR_SOURCE/sources/ui/NOTICE-ODR" "$root/usr/share/licenses/NOTICE-ODR"
cp "$ODR_SOURCE/backend/device-identity-LICENSE.txt" "$root/usr/share/licenses/device-identity-MIT.txt"
cp "$ODR_SOURCE/VENDOR-NOTICE.txt" "$root/usr/share/licenses/VENDOR-NOTICE.txt"
for script in "$root/usr/sbin/odr-boot-profile" "$root/usr/sbin/odr-cache-recovery" "$root/usr/sbin/odr-read-identity" "$root/init" "$root/etc/init.d/odr-boot" "$root/usr/sbin/odr-start-ui" "$root/usr/sbin/odr-timesync" "$root/etc/udhcpc.script" "$root/etc/zcip.script" "$root/usr/share/odr-web/cgi-bin/"*.cgi; do
  "$qemu" "$root/bin/busybox" ash -n "$script"
done
"$qemu" "$root/bin/busybox" ash -n "$root/usr/sbin/odr-wifi"
for script in "$root/usr/sbin/odr-telnetd" "$root/usr/sbin/odr-ftpd" "$root/etc/udhcpc-wlan.script"; do
  "$qemu" "$root/bin/busybox" ash -n "$script"
done
"$qemu" "$root/bin/busybox" ash -n "$root/usr/share/odr/wifi-lib.sh"
for executable in hostapd hostapd_cli wpa_supplicant wpa_cli; do
  "$readelf" -h -l -d "$root/usr/sbin/$executable" > "$out/$executable.elf.txt"
  if grep -Eq 'INTERP|NEEDED' "$out/$executable.elf.txt"; then echo "Non-static: $executable" >&2; exit 1; fi
done
for executable in usr/sbin/to-the-rescue usr/sbin/odr-device-identity usr/sbin/odr-network bin/busybox usr/sbin/lighttpd usr/bin/recovery-ui-odr usr/sbin/odr-boot-slot usr/sbin/odr-sd-card usr/sbin/odr-system-sd usr/sbin/odr-api usr/sbin/odr-image-archive usr/sbin/odr-kernel-pack usr/sbin/odr-image-install usr/sbin/odr-backup usr/sbin/odr-firmware-boot usr/sbin/odr-nrf52 usr/sbin/odr-gpt usr/sbin/odr-screenshot usr/sbin/odr-menu-edit usr/sbin/odr-library usr/sbin/odr-restore usr/sbin/odr-history usr/bin/bsdtar usr/bin/curl usr/bin/mtools usr/sbin/mkfs.fat usr/sbin/fsck.fat usr/sbin/sfdisk usr/sbin/mkfs.ext4 usr/sbin/e2fsck usr/sbin/tune2fs; do
  "$readelf" -h -l -d "$root/$executable" > "$out/$(basename "$executable").elf.txt"
  if grep -Eq 'INTERP|NEEDED' "$out/$(basename "$executable").elf.txt"; then echo "Non-static: $executable" >&2; exit 1; fi
done
# Test the actual packaged configuration with only paths adapted to the host.
sed -e "s@/usr/share/odr-web@$root/usr/share/odr-web@g" -e "s@/run/lighttpd@$out/lighttpd@g" "$root/etc/lighttpd/lighttpd.conf" > "$out/lighttpd-check.conf"
"$qemu" "$root/usr/sbin/lighttpd" -tt -f "$out/lighttpd-check.conf" > "$out/lighttpd-config-test.log" 2>&1

echo 'Packing model-specific Android boot images'
fakeroot sh "$ODR_SOURCE/pack-rootfs.sh" "$root" "$out"
for model in dreamone dreamtwo; do
  python3 "$ODR_SOURCE/tools/mkbootimg-aosp" --base 0 --pagesize 2048 --kernel_offset 0x1080000 --second_offset 0x1000000 --ramdisk_offset 0x4000000 --tags_offset 0x100 --board dreambox \
    --kernel "$ODR_SOURCE/vendor/kernel.gz" --second "$ODR_SOURCE/vendor/$model.dtb" --ramdisk "$out/odr-rescue-1.2.cpio.gz" \
    --cmdline 'console=ttyS0,1000000 rdinit=/init root=/dev/ram0 rw no_console_suspend logo=osd0,loaded,0x7f800000 vout=1080p60hz,enable hdmimode=1080p60hz fb_width=1280 fb_height=720 odr.sd_abi=1 odr.boot=internal' \
    -o "$out/odr-rescue-1.2-$model.bootimg"
  test "$(wc -c < "$out/odr-rescue-1.2-$model.bootimg")" -le 33554432
done
sh "$ODR_SOURCE/tools/build-recovery-sd.sh" "$root" "$out" "$qemu"
for model in one two; do
  "$qemu" "$ODR_WORK/backend-arm64/test-firmware" "$out/odr-rescue-1.2-dream$model.bootimg" "$model" "$ODR_SOURCE/vendor" internal >> "$out/backend-arm64-tests.log"
  "$qemu" "$ODR_WORK/backend-arm64/test-firmware" "$out/odr-recovery-1.2-dream$model.bootimg" "$model" "$ODR_SOURCE/vendor" sd >> "$out/backend-arm64-tests.log"
done
cp "$ODR_SOURCE/README.md" "$out/README.md"
cp "$ODR_SOURCE/VENDOR-NOTICE.txt" "$out/VENDOR-NOTICE.txt"
cp "$ODR_SOURCE/tools/NOTICE.txt" "$out/mkbootimg-NOTICE.txt"
cp "$ODR_SOURCE/vendor/manifest.sha256" "$out/vendor-manifest.sha256"
printf 'Compiler: %s\nGCC: %s\nUserland: musl 1.2.5, BusyBox 1.37.0, lighttpd 1.4.85, ODR 1.2\n' "$odr_cc" "$odr_version" > "$out/build-info.txt"
cd "$out"
sha256sum *.bootimg *.sdimg *.cpio.gz *.rootfs.tar.gz > SHA256SUMS
wc -c *.bootimg *.cpio.gz > sizes.txt
printf 'ODR 1.2 offline build complete. Hardware rescue boot remains to be tested.\n' > COMPLETE
cat COMPLETE sizes.txt
