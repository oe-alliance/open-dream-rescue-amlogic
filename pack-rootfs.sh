#!/bin/sh
# Invoked under fakeroot solely inside the dedicated build output directory.
set -eu
root=$1
out=$2
cd "$root"
mknod -m 600 dev/console c 5 1
mknod -m 666 dev/null c 1 3
find . -exec touch -h -d "@${SOURCE_DATE_EPOCH}" {} +
find . -print0 | LC_ALL=C sort -z | cpio --null -o -H newc --owner=0:0 --reproducible > "$out/odr-rescue-1.2.cpio" 2> "$out/cpio-build.log"
gzip -9 -n -c "$out/odr-rescue-1.2.cpio" > "$out/odr-rescue-1.2.cpio.gz"
tar --sort=name --mtime="@${SOURCE_DATE_EPOCH}" --owner=0 --group=0 --numeric-owner -czf "$out/odr-rescue-1.2.rootfs.tar.gz" .
cpio -itv < "$out/odr-rescue-1.2.cpio" > "$out/rootfs-list.txt" 2>&1
