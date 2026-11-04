#!/bin/sh
# Offline static dependencies for image extraction, HTTPS, filesystems and SD.
# Telnet/FTP remain BusyBox applets. This does not build any SSH daemon.
set -eu
: "${ODR_TOOLS_WORK:?}" "${ODR_TOOLS_ARCHIVES:?}" "${ODR_MUSL:?}" "${ODR_REALGCC:?}" "${OE_COMPONENTS:?}"
source=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
case "$ODR_TOOLS_WORK" in /*) ;; *) exit 1 ;; esac
mkdir -p "$ODR_TOOLS_WORK"
test -z "$(ls -A "$ODR_TOOLS_WORK")"
mkdir -p "$ODR_TOOLS_WORK/log" "$ODR_TOOLS_WORK/rootfs/usr/bin" "$ODR_TOOLS_WORK/rootfs/usr/sbin" "$ODR_TOOLS_WORK/rootfs/usr/share/licenses"
out="$ODR_TOOLS_WORK/rootfs"
deps="$ODR_TOOLS_WORK/deps"
log="$ODR_TOOLS_WORK/log"
jobs=${ODR_JOBS:-4}
cd "$ODR_TOOLS_ARCHIVES"
sha256sum -c "$source/recovery-tools.sha256" > "$log/archive-verification.txt"
export LC_ALL=C SOURCE_DATE_EPOCH=1793491200
export REALGCC="$ODR_REALGCC" CC="$ODR_MUSL/bin/musl-gcc"
cross="$OE_COMPONENTS/x86_64/binutils-cross-aarch64/usr/bin/aarch64-oe-linux/aarch64-oe-linux"
export AR="$cross-ar" RANLIB="$cross-ranlib" STRIP="$cross-strip"
export CFLAGS='-Os -ffunction-sections -fdata-sections'
export CPPFLAGS="-I$deps/include" LDFLAGS="-static -L$deps/lib -Wl,--gc-sections"
export PKG_CONFIG_LIBDIR="$deps/lib/pkgconfig" PKG_CONFIG_PATH=
mkdir -p "$deps/lib" "$deps/include"
unpack() { tar -xf "$ODR_TOOLS_ARCHIVES/$1" -C "$ODR_TOOLS_WORK"; cd "$ODR_TOOLS_WORK/$2"; }
save() { "$STRIP" --strip-all -o "$out/$2" "$1"; }

echo 'Building zlib'
unpack zlib-1.3.2.tar.gz zlib-1.3.2
./configure --static --prefix="$deps" > "$log/zlib.log" 2>&1
make -j"$jobs" >> "$log/zlib.log" 2>&1
make install >> "$log/zlib.log" 2>&1
cp LICENSE "$out/usr/share/licenses/zlib.txt"

echo 'Building bzip2'
unpack bzip2-1.0.8.tar.gz bzip2-1.0.8
make -j"$jobs" libbz2.a CC="$CC" AR="$AR" RANLIB="$RANLIB" CFLAGS="$CFLAGS" > "$log/bzip2.log" 2>&1
cp libbz2.a "$deps/lib/"
cp bzlib.h "$deps/include/"
cp LICENSE "$out/usr/share/licenses/bzip2.txt"

echo 'Building liblzma'
unpack xz-5.8.4.tar.gz xz-5.8.4
./configure --host=aarch64-linux-musl --prefix="$deps" --disable-shared --enable-static --disable-nls --disable-doc --disable-xz --disable-xzdec --disable-lzmadec --disable-lzmainfo --disable-scripts > "$log/xz.log" 2>&1
make -j"$jobs" >> "$log/xz.log" 2>&1
make install >> "$log/xz.log" 2>&1
cp COPYING "$out/usr/share/licenses/xz-COPYING.txt"
cp COPYING.0BSD "$out/usr/share/licenses/xz-0BSD.txt"

echo 'Building libarchive and bsdtar'
unpack libarchive-3.8.10.tar.gz libarchive-3.8.10
./configure --host=aarch64-linux-musl --prefix="$deps" --disable-shared --enable-static --disable-bsdcpio --disable-bsdcat --disable-bsdunzip --without-nettle --without-openssl --without-expat --without-xml2 --without-lz4 --without-zstd --without-iconv --disable-acl > "$log/libarchive.log" 2>&1
make -j"$jobs" LDFLAGS="-all-static -L$deps/lib -Wl,--gc-sections" >> "$log/libarchive.log" 2>&1
make install >> "$log/libarchive.log" 2>&1
save bsdtar usr/bin/bsdtar
cp COPYING "$out/usr/share/licenses/libarchive.txt"

echo 'Building OpenSSL for HTTPS downloads'
unpack openssl-3.6.0.tar.gz openssl-3.6.0
./Configure linux-aarch64 no-shared no-tests no-dso no-module no-legacy no-engine no-comp no-zlib --prefix="$deps" --libdir=lib > "$log/openssl.log" 2>&1
make -j"$jobs" build_sw >> "$log/openssl.log" 2>&1
make install_dev >> "$log/openssl.log" 2>&1
cp LICENSE.txt "$out/usr/share/licenses/OpenSSL.txt"

echo 'Building static curl'
unpack curl-8.23.0.tar.xz curl-8.23.0
./configure --host=aarch64-linux-musl --prefix="$deps" --disable-shared --enable-static --with-openssl="$deps" --with-zlib="$deps" --without-libpsl --without-libidn2 --without-librtmp --without-libssh2 --without-libssh --without-nghttp2 --without-nghttp3 --without-ngtcp2 --without-zstd --without-brotli --disable-ldap --disable-ldaps --disable-rtsp --disable-dict --disable-telnet --disable-tftp --disable-pop3 --disable-imap --disable-smtp --disable-smb --disable-gopher --disable-mqtt --with-ca-bundle=/etc/ssl/certs/ca-certificates.crt > "$log/curl.log" 2>&1
make -j"$jobs" LDFLAGS="-all-static -L$deps/lib -Wl,--gc-sections" >> "$log/curl.log" 2>&1
save src/curl usr/bin/curl
cp COPYING "$out/usr/share/licenses/curl.txt"

echo 'Building FAT filesystem tools'
unpack dosfstools-4.2.tar.gz dosfstools-4.2
./configure --host=aarch64-linux-musl --prefix=/usr --without-udev --without-iconv > "$log/dosfstools.log" 2>&1
make -j"$jobs" >> "$log/dosfstools.log" 2>&1
save src/mkfs.fat usr/sbin/mkfs.fat
save src/fsck.fat usr/sbin/fsck.fat
cp COPYING "$out/usr/share/licenses/dosfstools.txt"

echo 'Building FAT image access tools'
unpack mtools-4.0.49.tar.bz2 mtools-4.0.49
./configure --host=aarch64-linux-musl --prefix=/usr --without-x > "$log/mtools.log" 2>&1
make -j"$jobs" >> "$log/mtools.log" 2>&1
save mtools usr/bin/mtools
for tool in mcopy mdir mformat mmd; do ln -s mtools "$out/usr/bin/$tool"; done
cp COPYING "$out/usr/share/licenses/mtools.txt"

echo 'Building GPT/partition tools'
unpack util-linux-2.42.4.tar.xz util-linux-2.42.4
./configure --host=aarch64-linux-musl --prefix="$deps" --disable-shared --enable-static --disable-all-programs --enable-fdisks=check --enable-libfdisk --enable-libblkid --enable-libuuid --enable-libsmartcols --disable-nls --without-systemd --without-ncurses --without-ncursesw --without-readline --without-python --disable-use-tty-group > "$log/util-linux.log" 2>&1
make -j"$jobs" LDFLAGS="-all-static -L$deps/lib -Wl,--gc-sections" >> "$log/util-linux.log" 2>&1
make install >> "$log/util-linux.log" 2>&1
save sfdisk usr/sbin/sfdisk
cp Documentation/licenses/COPYING.GPL-2.0-or-later "$out/usr/share/licenses/util-linux-GPL.txt"

echo 'Building ext filesystem tools'
unpack e2fsprogs-1.47.4.tar.gz e2fsprogs-1.47.4
./configure --host=aarch64-linux-musl --prefix=/usr --disable-elf-shlibs --disable-nls --disable-fuse2fs --disable-libarchive --disable-uuidd --disable-e2initrd-helper --without-crond-dir --with-root-prefix= --with-udev-rules-dir=no > "$log/e2fsprogs.log" 2>&1
make -j"$jobs" >> "$log/e2fsprogs.log" 2>&1
save misc/mke2fs usr/sbin/mkfs.ext4
save e2fsck/e2fsck usr/sbin/e2fsck
save misc/tune2fs usr/sbin/tune2fs
cp NOTICE "$out/usr/share/licenses/e2fsprogs.txt"

echo 'Checking all tool ELFs'
for file in "$out/usr/bin/bsdtar" "$out/usr/bin/curl" "$out/usr/bin/mtools" "$out/usr/sbin/"*; do
  "$cross-readelf" -l -d "$file" > "$log/$(basename "$file").elf.txt"
  if grep -Eq 'INTERP|NEEDED' "$log/$(basename "$file").elf.txt"; then echo "Non-static: $file" >&2; exit 1; fi
done
printf 'Static recovery tools built; integration and file-based operation tests follow.\n' > "$ODR_TOOLS_WORK/COMPLETE"
