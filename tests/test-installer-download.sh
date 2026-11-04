#!/bin/sh
# Run on Linux with a generated installer. Never open receiver devices.
set -eu
installer=$1
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
sh "$installer" --help > "$work/file-help"
cat "$installer" | sh -s -- --help > "$work/pipe-help"
cmp "$work/file-help" "$work/pipe-help"
sed '/^main "\$@"/d' "$installer" > "$work/functions"
. "$work/functions"
# Use a real pseudo-terminal to exercise the prompt with a piped script.
cp "$work/functions" "$work/prompt"
echo 'if confirm_plan; then echo ACCEPTED; else echo CANCELLED; fi' >> "$work/prompt"
printf 'y\n' | script -qec "cat '$work/prompt' | sh" /dev/null > "$work/answer"
grep -q ACCEPTED "$work/answer"
printf '\n' | script -qec "cat '$work/prompt' | sh" /dev/null > "$work/answer"
grep -q CANCELLED "$work/answer"
unpack_helper > "$work/helper"
expected=$(sed -n "s/.*= '\([0-9a-f]\{64\}\)' ] || die 'Installer is incomplete.*/\1/p" "$installer")
printf '%s  %s\n' "$expected" "$work/helper" | sha256sum -c -
tmp=$work; model=one
dd if=/dev/zero of="$work/source" bs=1024 count=512 2>/dev/null
pin=$(sha256sum "$work/source"); pin=${pin%% *}
printf 'rescue 1.0 524288 %s %s/test.bootimg\n' "$pin" "$base" > "$work/catalog"
curl() { return 2; }
wget() {
	if [ "$1" = --version ]; then [ "$client" = gnu ] && echo 'GNU Wget 1.18'; return; fi
	if [ "$client" = busybox ] && [ "$1" != -O ]; then return 1; fi
	while [ "$1" != -O ]; do shift; done
	case "$3" in */rescue) cat "$work/catalog" > "$2" ;; */test.bootimg) cat "$work/source" > "$2" ;; *) return 1 ;; esac
}
for client in gnu busybox; do
	catalogue rescue rescue
	case "$client" in gnu) [ "$trust" = verified ] ;; busybox) [ "$trust" = pinned ] ;; esac
	payload "$work/download" "$pin"
	cmp "$work/source" "$work/download"
done
if (payload "$work/download" wrong-pin) >/dev/null 2>&1; then exit 1; fi
digest=deadbeef
if (payload "$work/download" "$digest") >/dev/null 2>&1; then exit 1; fi
echo 'PASS: file and pipe entry, embedded helper, failed curl, GNU and BusyBox wget, exact-size transfer, rejects bad pin/hash'
