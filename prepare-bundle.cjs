// Freeze the tracked build sources plus the separately supplied Dream inputs.
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const {execFileSync} = require('node:child_process');
const source = __dirname;
const vendor = path.resolve(process.env.ODR_VENDOR || path.join(source, 'vendor'));
const fixture = 'backend/fixtures/uboot-dreamtwo-known-old.bin';
const vendorList = 'vendor/manifest.sha256';
const digest = data => crypto.createHash('sha256').update(data).digest('hex');

function prepare(destination) {
  const output = path.resolve(destination);
  if (fs.existsSync(output)) throw Error('Output already exists: ' + output);
  fs.mkdirSync(path.dirname(output), {recursive: true});
  const temp = fs.mkdtempSync(path.join(path.dirname(output), '.odr-inputs-'));
  const manifest = [];
  function copy(file, name, expected) {
    const data = fs.readFileSync(file);
    const sha = digest(data);
    if (expected && sha !== expected) throw Error('Wrong SHA-256: ' + file);
    const target = path.join(temp, name);
    fs.mkdirSync(path.dirname(target), {recursive: true});
    fs.writeFileSync(target, data, {flag: 'wx'});
    manifest.push(sha + '  ' + name);
  }
  try {
    const files = execFileSync('git', ['ls-files', '-z', '--', 'build.sh', 'build-recovery-tools.sh',
      'pack-rootfs.sh', 'run-bitbake.sh', 'build-wifi-tools.sh', 'wifi-tools.sha256', 'tests/test-wifi.sh', 'README.md', 'VENDOR-NOTICE.txt', 'busybox.fragment',
      'recovery-tools.sha256', 'classes', 'conf', 'recipes', 'sources', 'backend', 'files', 'tools',
      'verify-image.cjs', 'verify-sd.cjs', vendorList, ':(exclude)sources/web/tests/**'],
      {cwd: source, encoding: 'utf8'}).split('\0').filter(Boolean);
    if (!files.includes(vendorList) || !files.includes('run-bitbake.sh')) throw Error('Missing Git build inputs');
    for (const file of files) copy(path.join(source, file), file);
    for (const row of fs.readFileSync(path.join(source, vendorList), 'utf8').trim().split(/\r?\n/)) {
      const match = /^([a-f0-9]{64})  ([\w./-]+)$/.exec(row);
      if (!match || match[2].startsWith('/') || match[2].split('/').includes('..')) throw Error('Invalid vendor manifest entry');
      copy(path.join(vendor, match[2]), 'vendor/' + match[2], match[1]);
    }
    copy(process.env.ODR_OLD_UBOOT || path.join(source, fixture), fixture,
      'aa50e1ca29a346d1d6d31ffe65b652bcb6c3f26c264cdcc8eeb88792c702dc2b');
    fs.writeFileSync(path.join(temp, 'inputs.sha256'), manifest.sort().join('\n') + '\n');
    fs.renameSync(temp, output);
    console.log(manifest.length + ' pinned inputs: ' + output);
  } catch (error) {
    fs.rmSync(temp, {recursive: true, force: true});
    throw error;
  }
}
if (process.argv.length !== 3) throw Error('Usage: node prepare-bundle.cjs NEW_BUNDLE_DIRECTORY');
prepare(process.argv[2]);
