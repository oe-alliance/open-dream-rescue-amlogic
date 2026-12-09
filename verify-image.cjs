// Independent verification of the distributed Android-v0/newc bootimage.
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const zlib = require('node:zlib');
const assert = require('node:assert/strict');
const file = path.resolve(process.argv[2]);
const model = process.argv[3];
const bootProfile = process.argv[4] || 'internal';
assert.ok(['internal','sd-recovery'].includes(bootProfile));
assert.ok(['dreamone', 'dreamtwo'].includes(model));
const bytes = fs.readFileSync(file);
const digest = data => crypto.createHash('sha256').update(data).digest('hex');
const round = (n, a) => Math.ceil(n / a) * a;
assert.equal(bytes.subarray(0, 8).toString(), 'ANDROID!');
assert.equal(bytes.readUInt32LE(36), 2048);
assert.equal(bytes.readUInt32LE(40), 0);
assert.equal(bytes.subarray(48, 64).toString().replace(/\0.*$/s, ''), 'dreambox');
assert.ok(bytes.length <= 32 * 1024 * 1024);
assert.equal(bytes.readUInt32LE(12), 0x1080000);
assert.equal(bytes.readUInt32LE(20), 0x4000000);
assert.equal(bytes.readUInt32LE(28), 0x1000000);
const cmdline = bytes.subarray(64, 576).toString().replace(/\0.*$/s, '');
assert.match(cmdline, /rdinit=\/init/);
assert.doesNotMatch(cmdline, /root=\/dev\/mmc/);
assert.match(cmdline, /(?:^| )odr.sd_abi=1(?: |$)/);
assert.ok(cmdline.includes(bootProfile === 'internal' ? 'odr.boot=internal' : `odr.boot=sd odr.model=${model.slice(5)}`));
const id = crypto.createHash('sha1');
const parts = {}; let cursor = 2048;
for (const [name, field] of [['kernel', 8], ['ramdisk', 16], ['second', 24]]) {
	const size = bytes.readUInt32LE(field);
	assert.ok(size > 0 && cursor + size <= bytes.length);
	parts[name] = bytes.subarray(cursor, cursor + size);
	id.update(parts[name]); id.update(bytes.subarray(field, field + 4));
	cursor += round(size, 2048);
}
assert.equal(cursor, bytes.length);
assert.deepEqual(id.digest(), bytes.subarray(576, 596));
assert.equal(digest(parts.kernel), '20285b74e79ae678506a744daefe51f54584c24829640108f89b5fe66175633a');
assert.equal(digest(parts.second), model === 'dreamone' ? '5f11f15ce857aea120722f395852fb3f0bfaf4bd06e01c4f288676b985358e55' : '646322a8f1243534e739c94cf02d4c9e6fadbfbd7946dc12f01a5c123dcfb3d6');
const cpio = zlib.gunzipSync(parts.ramdisk);
const entries = new Map(); cursor = 0; let trailer = false;
while (cursor + 110 <= cpio.length) {
	assert.equal(cpio.subarray(cursor, cursor + 6).toString(), '070701');
	const fields = Array.from({length: 13}, (_, i) => parseInt(cpio.subarray(cursor + 6 + i * 8, cursor + 14 + i * 8).toString(), 16));
	const [ino, mode, uid, gid, links, mtime, size, devMajor, devMinor, rdevMajor, rdevMinor, nameSize] = fields;
	assert.ok(fields.every(Number.isSafeInteger));
	assert.ok(nameSize > 0 && nameSize < 4096);
	const name = cpio.subarray(cursor + 110, cursor + 110 + nameSize - 1).toString().replace(/^\.\//, '');
	const dataStart = round(cursor + 110 + nameSize, 4);
	assert.ok(dataStart + size <= cpio.length);
	if (name === 'TRAILER!!!') { trailer = true; break; }
	assert.ok(!name.startsWith('/') && !name.split('/').includes('..') && !entries.has(name));
	assert.equal(uid, 0); assert.equal(gid, 0);
	entries.set(name, {mode, rdevMajor, rdevMinor, data: cpio.subarray(dataStart, dataStart + size)});
	cursor = round(dataStart + size, 4);
}
assert.ok(trailer);
const entry = name => { assert.ok(entries.has(name), `Missing ${name}`); return entries.get(name); };
for (const name of ['usr/sbin/odr-read-identity', 'init', 'etc/init.d/odr-boot', 'usr/sbin/odr-start-ui', 'usr/sbin/odr-timesync', 'etc/udhcpc.script', 'etc/udhcpc-wlan.script', 'usr/sbin/odr-telnetd', 'usr/sbin/odr-ftpd', 'usr/share/odr-web/cgi-bin/overview.cgi', 'usr/share/odr-web/cgi-bin/diagnostics.cgi']) {
	assert.equal(entry(name).mode & 0o170000, 0o100000);
	assert.ok(entry(name).mode & 0o111);
	assert.ok(entry(name).data.toString().startsWith('#!/bin/sh\n'));
}
for (const [name, major, minor] of [['dev/console', 5, 1], ['dev/null', 1, 3]]) {
	assert.equal(entry(name).mode & 0o170000, 0o020000);
	assert.equal(entry(name).rdevMajor, major); assert.equal(entry(name).rdevMinor, minor);
}
function resolveLink(name, depth = 0) {
	assert.ok(depth < 10);
	const item = entry(name);
	if ((item.mode & 0o170000) !== 0o120000) return name;
	const target = item.data.toString();
	return resolveLink(path.posix.normalize(target.startsWith('/') ? target.slice(1) : path.posix.join(path.posix.dirname(name), target)), depth + 1);
}
assert.equal(resolveLink('bin/sh'), 'bin/busybox');
assert.equal(resolveLink('sbin/init'), 'bin/busybox');
assert.equal(resolveLink('usr/sbin/ntpd'), 'bin/busybox');
for(const name of ['odr-device-identity','odr-network','odr-backup','odr-firmware-boot','odr-nrf52']) assert.equal(entry('usr/sbin/'+name).data.subarray(0,4).toString('hex'),'7f454c46');
assert.ok(entry('etc/inittab').data.toString().includes('::respawn:/usr/sbin/odr-timesync\n'));
assert.ok(entry('etc/inittab').data.toString().includes('::respawn:/usr/sbin/odr-network --watch\n'));
assert.ok(entry('etc/inittab').data.toString().includes('::once:/usr/sbin/odr-read-identity\n'));
const elfs = [];
for (const [name, item] of entries) {
	if (item.data.subarray(0, 4).toString('hex') !== '7f454c46') continue;
	assert.equal(item.data[4], 2); assert.equal(item.data.readUInt16LE(18), 183);
	if (item.data.readUInt16LE(16) === 1) { assert.ok(name.endsWith('.ko')); continue; }
	const offset = Number(item.data.readBigUInt64LE(32)), count = item.data.readUInt16LE(56), size = item.data.readUInt16LE(54);
	for (let i = 0; i < count; i++) assert.ok(![2, 3].includes(item.data.readUInt32LE(offset + i * size)), `Dynamic segment: ${name}`);
	elfs.push(name);
}
assert.deepEqual(elfs.sort(), ['usr/sbin/hostapd', 'usr/sbin/hostapd_cli', 'usr/sbin/wpa_supplicant', 'usr/sbin/wpa_cli', 'usr/sbin/to-the-rescue', 'usr/sbin/odr-device-identity', 'usr/sbin/odr-network', 'bin/busybox', 'usr/bin/bsdtar', 'usr/bin/curl', 'usr/bin/mtools', 'usr/bin/recovery-ui-odr', 'usr/sbin/e2fsck', 'usr/sbin/fsck.fat', 'usr/sbin/lighttpd', 'usr/sbin/mkfs.ext4', 'usr/sbin/mkfs.fat', 'usr/sbin/odr-api', 'usr/sbin/odr-menu-edit', 'usr/sbin/odr-screenshot', 'usr/sbin/odr-library', 'usr/sbin/odr-restore', 'usr/sbin/odr-history', 'usr/sbin/odr-backup', 'usr/sbin/odr-firmware-boot', 'usr/sbin/odr-nrf52', 'usr/sbin/odr-gpt', 'usr/sbin/odr-image-archive', 'usr/sbin/odr-image-install', 'usr/sbin/odr-kernel-pack', 'usr/sbin/odr-boot-slot', 'usr/sbin/odr-sd-card', 'usr/sbin/odr-system-sd', 'usr/sbin/sfdisk', 'usr/sbin/tune2fs'].sort());
for (const line of fs.readFileSync(path.join(path.dirname(file), 'vendor-manifest.sha256'), 'utf8').trim().split('\n')) {
	const [sha, name] = line.split('  ');
	if (name.startsWith('lib/') || name.startsWith('etc/')) assert.equal(digest(entry(name).data), sha);
	if (/^dream(one|two)(\/|\.dtb$)/.test(name)) assert.equal(digest(entry('usr/share/odr/vendor/' + name).data), sha);
}
assert.equal(entry('etc/rescue-version').data.toString(), '1.2\n');
assert.match(entry('etc/init.d/odr-boot').data.toString(), /mount -t ext4 -o ro,noload/);
assert.match(entry('etc/init.d/odr-boot').data.toString(), /umount \/mnt\/odr-data/);
assert.match(entry('etc/init.d/odr-boot').data.toString(), /if \[ "\$boot_profile" = internal \]; then/);
for(const script of ['usr/sbin/odr-boot-profile','usr/sbin/odr-cache-recovery'])assert.equal(entry(script).mode & 0o777,0o755);
assert.match(entry('etc/lighttpd/lighttpd.conf').data.toString(), /mod_cgi/);
assert.match(entry('etc/inittab').data.toString(), /::respawn:\/usr\/sbin\/odr-telnetd\n/);
assert.match(entry('usr/sbin/odr-telnetd').data.toString(), /telnetd -F -p 23 -l \/bin\/login/);
assert.match(entry('usr/sbin/odr-telnetd').data.toString(), /wifi-mode/);
assert.match(entry('etc/inittab').data.toString(), /::respawn:\/usr\/sbin\/odr-wifi/);
assert.equal(entry('usr/sbin/odr-wifi').mode & 0o777, 0o755);
assert.ok(entry('usr/share/odr/wifi-lib.sh').data.length);
assert.equal(resolveLink('usr/sbin/udhcpd'), 'bin/busybox');
assert.match(entry('etc/inittab').data.toString(), /::respawn:\/usr\/sbin\/odr-ftpd\n/);
assert.match(entry('usr/sbin/odr-ftpd').data.toString(), /tcpsvd -E -c 8 0\.0\.0\.0 21 \/usr\/sbin\/ftpd -w/);
assert.match(entry('etc/init.d/odr-boot').data.toString(), /wifi-saved/);
assert.match(entry('etc/init.d/odr-boot').data.toString(), /wifi-mode/);
assert.equal(entry('etc/passwd').data.toString(), 'root::0:0:root:/root:/bin/sh\n');
for (const name of ['usr/sbin/telnetd', 'usr/sbin/ftpd', 'usr/bin/tcpsvd', 'bin/login', 'usr/bin/passwd']) assert.equal(resolveLink(name), 'bin/busybox');
for (const name of entries.keys()) assert.ok(!/(^|\/)(tpmd|tpm-ca|autoflashd|flash-tarball|flash-nrf52)$/.test(name));
assert.ok(entry('etc/odr-rescue').data.length);
assert.match(entry('usr/sbin/odr-start-ui').data.toString(), /--rescue/);
assert.match(entry('etc/udhcpc.script').data.toString(), /zcip -f/);
assert.equal(resolveLink('sbin/zcip'), 'bin/busybox');
assert.match(entry('etc/odr-ota-base').data.toString(), /^https:\/\/raw.githubusercontent.com\/oe-alliance\/bootmenu\/master\n$/);
assert.ok((entry('etc/ssl/certs/ca-certificates.crt').data.toString().match(/BEGIN CERTIFICATE/g) || []).length >= 100);
assert.match(entry('etc/lighttpd/lighttpd.conf').data.toString(), /server.stream-request-body = 2/);
assert.match(entry('etc/lighttpd/lighttpd.conf').data.toString(), /\.ttf.*font\/ttf/);
for (const asset of ['styles.css','app.mjs']) assert.ok(entry('usr/share/odr-web/index.html').data.toString().includes(`${asset}?v=${digest(entry('usr/share/odr-web/'+asset).data).slice(0,16)}`));
for (const asset of ['model.mjs','progress.mjs','demo.mjs','qrcode.mjs']) assert.ok(entry('usr/share/odr-web/app.mjs').data.toString().includes(`${asset}?v=${digest(entry('usr/share/odr-web/'+asset).data).slice(0,16)}`));
for (const asset of ['OpenSans-Light.ttf','OpenSans-Regular.ttf','OpenSans-SemiBold.ttf','OFL-OpenSans.txt']) assert.ok(entry('usr/share/odr-web/'+asset).data.length);
for (const asset of ['OpenSans-Light.ttf','OpenSans-Regular.ttf','OpenSans-SemiBold.ttf']) assert.ok(entry('usr/share/odr-web/sw.js').data.toString().includes(`./${asset}`));
console.log(JSON.stringify({file, model, bootProfile, version:'1.2', bytes:bytes.length, sha256:digest(bytes), ramdiskBytes:parts.ramdisk.length, ramdiskSha256:digest(parts.ramdisk), entries:entries.size, staticUserspace:elfs, androidIdValid:true, deviceNodesValid:true, bootTested:false}, null, 2));
