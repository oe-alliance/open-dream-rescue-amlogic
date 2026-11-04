#!/bin/sh
# File-only fixtures. No mounts, block devices or image programs are used.
set -eu
backup=$(realpath "$1")
work=$(realpath "$2")
test_source=$(dirname "$(realpath "$0")")
mkdir "$work/backup-fixtures"
cd "$work/backup-fixtures"
${HOSTCC:-cc} -std=c99 -Wall -Wextra -Werror "$test_source/test-backup-stage.c" -o test-stage
./test-stage
${HOSTCC:-cc} -std=c99 -Wall -Wextra -Werror "$test_source/test-backup-meta.c" -o metadata-tool
mkdir -p root/etc/enigma2 root/usr/bin root/tmp root/dev root/boot root/var/lib/connman restore-image restore-settings
printf 'config.test=yes\n' >root/etc/enigma2/settings
printf 'root:x:0:0:root:/root:/bin/sh\n' >root/etc/passwd
printf '#!/bin/sh\ntouch %s/executed\n' "$PWD" >root/usr/bin/do-not-run
chmod 751 root/usr/bin/do-not-run
ln root/usr/bin/do-not-run root/usr/bin/hardlink
ln -s /outside-do-not-read root/etc/enigma2/external-link
ln -s /usr/bin/do-not-run root/usr/bin/absolute-link
printf 'stale temporary file\n' >root/tmp/excluded
printf 'device placeholder\n' >root/dev/excluded
printf 'outside settings scope\n' >root/etc/not-a-setting
printf 'Unicode filename\n' >root/etc/enigma2/Größe
./metadata-tool set root/etc/enigma2/settings
mkdir -p root/var/lib/samba/msg.sock
./metadata-tool socket root/var/lib/samba/msg.sock/123
printf 'persistent data\n' >root/var/lib/samba/state.tdb
dd if=/dev/urandom of=root/usr/bin/data bs=65536 count=3 status=none
truncate -s 1048576 root/boot/sparse-file
printf 'tail' | dd of=root/boot/sparse-file bs=1 seek=1048572 conv=notrunc status=none
find root -type f -exec sha256sum '{}' + | sort >before.sha256
"$backup" --directory "$PWD/root" image "$PWD/image.tar.gz" 10485760
gzip -t image.tar.gz
tar --xattrs --xattrs-include='*' -xpf image.tar.gz -C restore-image
./metadata-tool compare root/etc/enigma2/settings restore-image/etc/enigma2/settings
cmp root/usr/bin/data restore-image/usr/bin/data
cmp root/boot/sparse-file restore-image/boot/sparse-file
[ -S root/var/lib/samba/msg.sock/123 ] && [ ! -e restore-image/var/lib/samba/msg.sock/123 ]
cmp root/var/lib/samba/state.tdb restore-image/var/lib/samba/state.tdb
cmp root/etc/enigma2/Größe restore-image/etc/enigma2/Größe
[ "$(stat -c %a restore-image/usr/bin/do-not-run)" = 751 ]
[ "$(stat -c %i restore-image/usr/bin/do-not-run)" = "$(stat -c %i restore-image/usr/bin/hardlink)" ]
[ "$(readlink restore-image/usr/bin/absolute-link)" = /usr/bin/do-not-run ]
[ "$(readlink restore-image/etc/enigma2/external-link)" = /outside-do-not-read ]
[ ! -e restore-image/tmp/excluded ]
[ ! -e restore-image/dev/excluded ]
[ ! -e executed ]
"$backup" --directory "$PWD/root" settings "$PWD/settings.tar.gz" 10485760
tar --xattrs --xattrs-include='*' -xpf settings.tar.gz -C restore-settings
./metadata-tool compare root/etc/enigma2/settings restore-settings/etc/enigma2/settings
cmp root/etc/enigma2/settings restore-settings/etc/enigma2/settings
cmp root/etc/passwd restore-settings/etc/passwd
[ ! -e restore-settings/etc/not-a-setting ]
[ ! -e restore-settings/usr/bin/data ]
[ "$(readlink restore-settings/etc/enigma2/external-link)" = /outside-do-not-read ]
if "$backup" --directory "$PWD/root" image "$PWD/too-small.tar.gz" 32; then exit 1; fi
[ ! -e too-small.tar.gz ]
printf 'preserve existing output\n' >existing.tar.gz
cp existing.tar.gz expected
if "$backup" --directory "$PWD/root" image "$PWD/existing.tar.gz" 10485760; then exit 1; fi
cmp expected existing.tar.gz
if "$backup" --directory "$PWD/root" image "$PWD/root/inside.tar.gz" 10485760; then exit 1; fi
[ ! -e root/inside.tar.gz ]
find root -type f -exec sha256sum '{}' + | sort >after.sha256
cmp before.sha256 after.sha256
printf 'PASS: image/settings contents, sparse data, hardlinks, symlinks, permissions, ACL/xattrs, nanosecond mtime, UTF-8 paths, exclusions, size limit, existing output, no source changes or program execution.\n'
