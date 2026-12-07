#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
set -eu
tool=${1:-./odr-menu-edit}
work=$(mktemp -d "${TMPDIR:-/tmp}/odr-menu-test.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
cat > "$work/valid" <<'EOF'
details=0
timeout=5
fb_pos=100,400
fb_size=1080,300
default=1
[First image]
cmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm 1080000;
arg=${bootargs} root=/dev/mmcblk0p5 rootwait rw
[Recovery]
cmd=imgread kernel recovery ${loadaddr} 0; bootm ${loadaddr};
arg=${bootargs}
EOF
"$tool" --validate "$work/valid" | grep -q 'Boot menu valid: 2 entries, default 2, timeout 5 s.'
cat > "$work/bad-default" <<'EOF'
default=4
[Only]
cmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm 1080000;
EOF
if "$tool" --validate "$work/bad-default" >/dev/null 2>&1; then
  echo 'FAIL: out-of-range default accepted' >&2
  exit 1
fi
cat > "$work/bad-command" <<'EOF'
[First]
cmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;
cmd=ext4load mmc 1:6 1080000 /boot/kernel.img;bootm;
EOF
if "$tool" --validate "$work/bad-command" >/dev/null 2>&1; then
  echo 'FAIL: duplicate command accepted' >&2
  exit 1
fi
cat > "$work/bad-title" <<'EOF'
[bad
title]
cmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm;
EOF
if "$tool" --validate "$work/bad-title" >/dev/null 2>&1; then
  echo 'FAIL: malformed title accepted' >&2
  exit 1
fi
printf 'PASS boot-menu validator: canonical valid menu, default range, command and title checks\n'
