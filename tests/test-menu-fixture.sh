#!/bin/sh
set -eu
src=$(CDPATH= cd "$(dirname "$0")/.." && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
wrappers=''
for name in fopen open access unlink mkdtemp unshare mount umount odr_config_save odr_config_load; do wrappers="$wrappers -Wl,--wrap=$name"; done
cc -std=c99 -Wall -Wextra -Werror -I"$src/backend" "$src/tests/menu-fixture.c" "$src/backend/menu-repair.c" "$src/backend/config-file.c" "$src/backend/sha256.c" $wrappers -o test
./test
