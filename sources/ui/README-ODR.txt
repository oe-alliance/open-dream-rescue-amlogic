ODR - Open Dream Rescue: native UI 1.0 (live test)
=========================================

Separate test binary recovery-ui-odr. The existing recovery-ui daemon and
init script are not replaced or installed by this experiment.
The user-selected first new rescue version is 1.0. Its separate offline
image recipe and RAM startup are documented in ../odr-rescue/README.txt.

The user-selected basis is dreambox-bootmenu, commit
e951143d33d2b7a16c2c781e77bae8186a8f34df, version 1.8 in its source.
Ported: 8-bit Open Sans glyph rendering, centered scrolling slot selection,
bootconfig section/title interpretation, remote navigation/hold semantics.
The graphite/orange palette follows the requested THAMER 7 direction.
All early UART/MMIO code, fixed RAM addresses, boot environment writes,
countdowns, last-boot records and automatic boot decisions are absent.

The lower screen always provides the IP/web URL and a browser-access hint.
There are no HDMI logos. The screen waits indefinitely; timeout=0 or 5 in
bootconfig never starts a slot. Up/down selects; left/right selects first/last;
digits1..9 are shortcuts. OK shows a test confirmation only; it never boots.
INFO/HELP/blue opens diagnostics, BACK returns, EXIT/ESC/red ends the test.

Data is read from proc/sys and /data/bootconfig.txt. Slots must exist as actual
GPT rootfs partitions; a bootconfig title is attached only to a matching known
ext4load mmc1:<partition> /boot/kernel.img entry. Recovery/SD/unknown targets
are not invented as image slots. No command/arg line is executed. Labels do
not certify image validity. Numeric partition parsing supports p10 and above;
the current explicit inventory bound is64 slots, not a three/four-slot limit.
Legacy layout without identifiable slots is shown without invented targets.
Live network/inventory refreshes every2s, preserving selection by device ID.

Bluetooth remote handling
-------------------------
The U-Boot original reads nRF52 UART frames directly (tag0x18, six key bytes).
On the live One, Linux instead provides:
  dreambox remote control (bluetooth le)
  dreambox remote control (native)
  dreambox advanced remote control (native)
The UI discovers evdev devices by capability, never by fixed event number.
It also keeps aml_keypad when Dream drivers exist: the native devices can be
present without delivering keys. It does not take exclusive grabs.
The same key across IR/BT within250ms is treated as a
handover; up/down repeats after400ms at most every80ms. OK/EXIT never repeat.
Physical IR/BT presses still require a hardware test. The final initramfs must
load the matched fp_dev/stb_core/dreambox_rc2 driver stack; the raw U-Boot UART
reader cannot run alongside those Linux drivers. Pairing and battery/firmware
queries are not implemented here. No frontprocessor writes or updates.

Both model DTBs already include the Dream IR addresses 0x32, 0x33, 0x34 and
0x35; the matching dreambox_rc2 module also contains both NEC layouts.
For reports of a non-working remote, capture Linux input events without
taking over the display: recovery-ui-odr --monitor-inputs 60
The monitor includes devices rejected by the normal UI capability check.

Build
-----
  make recovery-ui-odr CC=<musl-gcc> PKG_CONFIG=true STATIC=1
The binary only needs libc. Font glyphs are embedded; no LVGL/TTF runtime,
libmnl, liblzma or external image assets are required for this target.
Full isolated build script: ../analysis/build-odr-native-test.sh
Uses the current atv8.1 release/dms922x GCC16.2 toolchain and pinned musl1.2.5.
Build and tests run as oe1 in /tmp on192.168.0.112.

Tests without taking over HDMI
-----------------------------
  ./recovery-ui-odr --preview /tmp/odr-new.ppm --demo --keys down,down
  ./recovery-ui-odr --preview /tmp/odr-live-new.ppm
  ./recovery-ui-odr --list-inputs
For the temporary web preview on the running One, append
  --web-port 8874 --interface wlan0
This server is bound to WLAN .84, while the box also has Ethernet .57.
The default is HTTP port80 for the final rescue; the IP still refreshes live.
Preview files must not already exist. The same C renderer runs for files and
HDMI. --demo is explicitly marked; normal mode reads actual device information.
--root <fixture> is for a local fake proc/sys/data tree in file tests only.

HDMI test, after Enigma2 has been deliberately stopped by the operator:
  ./recovery-ui-odr --test-display
  ./recovery-ui-odr --test-display --demo
Optional --input /dev/input/eventN restricts inputs to one explicit device;
automatic discovery is preferable for the combined IR/BT path.
This command refuses while Enigma2 is running. It changes neither services nor
video modes. It supports the existing RGB565/XRGB8888 framebuffer and restores
captured pixels/TTY mode on normal exit, SIGINT or SIGTERM. SIGKILL/power loss
cannot run cleanup. Framebuffer and actual remote behavior remain unvalidated
until a display test on One/Two. Front LCD/OLED uses the separate old baseline;
it is not taken over by this test binary. No firmware, flash or reboot code.

Licenses
--------
The ported bootmenu code is GPL-3.0-only, copyright2026 OE-Alliance.
fonts/bootmenu-*.h are unmodified generated headers from that source.
Their Roboto glyphs are Apache-2.0. Full texts in licenses/ODR-GPL-3.0.txt
and licenses/Roboto-LICENSE.txt. fonts/odr-fonts.h is generated from
Open Sans (SIL OFL 1.1); see licenses/OFL-opensans.txt. Source provenance
is recorded in NOTICE-ODR.

Standalone slot-start development (2026-11-01)
--------------------------------------------
The source now additionally offers --rescue. It requires /etc/odr-rescue and
calls /usr/sbin/odr-boot-slot only after explicit confirmation. The helper
performs its own standalone-RAM/device/kernel checks and owns the job lock.
Preview and --test-display cannot request a start. The current Build-v8
bootimages still start --test-display and do not package that helper/marker.
See ../analysis/ODR-SLOTSTART-20261101.txt for tests and remaining integration.
The old statements about no reboot code above apply to the test modes.
