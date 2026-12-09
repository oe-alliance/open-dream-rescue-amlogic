#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
set -eu
tool=${1:-./odr-library}
work=$(mktemp -d "${TMPDIR:-/tmp}/odr-library-test.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
export ODR_DATA_ROOT="$work/data"
export ODR_RUN_ROOT="$work/run"
export ODR_LIBRARY_MODEL=two
mkdir -p "$ODR_DATA_ROOT" "$ODR_RUN_ROOT/image-Aa0102"
printf 'model=two\nprofile=modern\nexpanded=4096\nentries=1\n' > "$ODR_RUN_ROOT/image-Aa0102/plan"
printf 'Library test image\n' > "$ODR_RUN_ROOT/image-Aa0102/name"
printf 'rootfs-data\n' > "$ODR_RUN_ROOT/image-Aa0102/rootfs"
printf 'kernel-data\n' > "$ODR_RUN_ROOT/image-Aa0102/kernel.gz"
printf 'dtb-data\n' > "$ODR_RUN_ROOT/image-Aa0102/model.dtb"
"$tool" --save "$ODR_RUN_ROOT/image-Aa0102" | grep -q 'Saved image Aa0102'
[ -f "$ODR_DATA_ROOT/odr-library/Aa0102/manifest" ]
"$tool" --list "$work/list.json"
grep -q '"id":"Aa0102"' "$work/list.json"
grep -q '"name":"Library test image"' "$work/list.json"
"$tool" --use Aa0102 | grep -qi 'ready'
[ -f "$ODR_RUN_ROOT/image.current" ]
[ "$(cat "$ODR_RUN_ROOT/image.current")" = Aa0102 ]
[ -f "$ODR_RUN_ROOT/image-Aa0102/rootfs" ]
if "$tool" --save "$ODR_RUN_ROOT/image-Aa0102" >/dev/null 2>&1; then
  echo 'FAIL: duplicate library save accepted' >&2
  exit 1
fi
printf 'damaged\n' > "$ODR_DATA_ROOT/odr-library/Aa0102/rootfs"
if "$tool" --use Aa0102 >/dev/null 2>&1; then
  echo 'FAIL: damaged library component accepted' >&2
  exit 1
fi
"$tool" --delete Aa0102 | grep -q 'Deleted saved image'
[ ! -e "$ODR_DATA_ROOT/odr-library/Aa0102" ]
if "$tool" --use Aa0102 >/dev/null 2>&1; then
  echo 'FAIL: deleted library image reused' >&2
  exit 1
fi
"$tool" --list "$work/empty.json"
grep -q '"entries":\[\]' "$work/empty.json"
backup_id=0123456789abcdef0123456789abcdef
mkdir -p "$ODR_RUN_ROOT/backup-$backup_id"
printf 'backup-archive\n' > "$ODR_RUN_ROOT/backup-$backup_id/backup.tar.gz"
printf 'Dreambox Two slot 5 image backup\n' > "$ODR_RUN_ROOT/backup-$backup_id/name"
"$tool" --backup-save "$ODR_RUN_ROOT/backup-$backup_id" image mmcblk0p5 | grep -q "Saved backup $backup_id"
"$tool" --backup-list "$work/backups.json"
grep -q "\"id\":\"$backup_id\"" "$work/backups.json"
grep -q '"kind":"image"' "$work/backups.json"
grep -q '"slot":"mmcblk0p5"' "$work/backups.json"
"$tool" --backup-export "$backup_id" "$work/export.tar.gz" | grep -q 'Exported saved backup'
cmp "$work/export.tar.gz" "$ODR_RUN_ROOT/backup-$backup_id/backup.tar.gz"
"$tool" --backup-delete "$backup_id" | grep -q 'Deleted saved backup'
[ ! -e "$ODR_DATA_ROOT/odr-backups/$backup_id" ]
printf 'PASS image library: save, list, verified use, damaged rejection, delete; backup save/list/export/delete\n'
