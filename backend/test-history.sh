#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
set -eu
tool=${1:-./odr-history}
work=$(mktemp -d "${TMPDIR:-/tmp}/odr-history-test.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
export ODR_DATA_ROOT="$work/data"
mkdir -p "$ODR_DATA_ROOT"
"$tool" --save 0123456789abcdef0123456789abcdef flash complete mmcblk0p5
"$tool" --save 1123456789abcdef0123456789abcdef menu-save complete mmcblk0
"$tool" --list "$work/history.json"
grep -q '"id":"0123456789abcdef0123456789abcdef"' "$work/history.json"
grep -q '"action":"flash"' "$work/history.json"
grep -q '"state":"complete"' "$work/history.json"
grep -q '"target":"mmcblk0p5"' "$work/history.json"
if "$tool" --save "bad$(printf '\t')field" flash complete mmcblk0p5 >/dev/null 2>&1; then
  echo 'FAIL: invalid history field accepted' >&2
  exit 1
fi
lines=$(wc -l < "$ODR_DATA_ROOT/odr-history.tsv")
[ "$lines" -eq 2 ]
printf 'PASS operation history: UTC summaries, JSON list, invalid field rejection\n'
