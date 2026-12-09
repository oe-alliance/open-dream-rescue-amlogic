import {orderedSlots, requireSlot, flashPlan, storageLabel, storageCheckText, legacyTarget, recoveryWifi, wifiCredentials} from './model.mjs';
import {demoDevice, demoCatalog, demoImage} from './demo.mjs';
import {progressView, terminalText} from './progress.mjs';
import qrcode from './qrcode.mjs';

const main = document.querySelector('main');
const demo = new URLSearchParams(location.search).get('demo') === '1';
let device;
let image = null;
let selectedSlot = null;
let currentStep = 1;
let source = 'upload';
let noticeTimer;
let job = null;
let pollingJob = null;
let catalogue = null;
let catalogueError = null;
let firmwareCatalog = null;
let firmwareError = null;
let pendingFirmware = null;
let rescueOffer = null, rescueError = null;
let menuDraft = null;
let screenshotNonce = Date.now();
const escape = value => String(value ?? '').replace(/[&<>"']/g, char => ({'&':'&amp;','<':'&lt;','>':'&gt;','"':'&quot;',"'":'&#39;'}[char]));
const disabled = value => value ? ' disabled title="Currently unavailable"' : '';
const capable = action => demo || device?.capabilities?.[action] === true;
const bytes = value => Number.isFinite(value) ? `${(value / 1073741824).toFixed(2)} GiB` : 'Unknown';
const shortBytes = value => {
  if (!Number.isFinite(value) || value < 0) return 'Unknown';
  if (value >= 1073741824) return `${(value / 1073741824).toFixed(2)} GiB`;
  if (value >= 1048576) return `${(value / 1048576).toFixed(1)} MiB`;
  return `${Math.max(0, Math.round(value / 1024))} KiB`;
};
const uptimeText = seconds => {
  if (!Number.isFinite(seconds) || seconds < 0) return 'Unknown';
  const days = Math.floor(seconds / 86400), hours = Math.floor(seconds % 86400 / 3600), minutes = Math.floor(seconds % 3600 / 60);
  return days ? `${days}d ${String(hours).padStart(2, '0')}:${String(minutes).padStart(2, '0')}` : `${String(hours).padStart(2, '0')}:${String(minutes).padStart(2, '0')}`;
};
const wifiQrText = (ssid, password) => `WIFI:T:WPA;S:${String(ssid).replace(/([\\;,:"])/g, '\\$1')};P:${String(password).replace(/([\\;,:"])/g, '\\$1')};;`;
function qrMarkup(value, label) {
  try {
    const qr = qrcode(0, 'M');
    qr.addData(value);
    qr.make();
    return `<div class="qr" role="img" aria-label="${escape(label)}">${qr.createSvgTag({cellSize:3, margin:2})}</div>`;
  } catch (error) { return ''; }
}
const copyButton = (value, label) => `<button type="button" class="secondary copy-button" data-copy="${escape(value)}" aria-label="${escape(label)}">Copy</button>`;
async function copyText(value) {
  try {
    await navigator.clipboard.writeText(value);
  } catch (error) {
    const area = document.createElement('textarea');
    area.value = value; area.setAttribute('readonly', ''); area.style.position = 'fixed'; area.style.opacity = '0';
    document.body.appendChild(area); area.select();
    const copied = document.execCommand && document.execCommand('copy');
    area.remove();
    if (!copied) throw new Error('Copy is not available in this browser.');
  }
}
function healthCard(showLink = true) {
  const health = device.health || {};
  const memory = device.hardware?.memory;
  const root = health.root;
  const menu = device.bootMenu;
  const load = Array.isArray(health.load) ? health.load : [];
  const issues = [];
  if (root && Number.isFinite(root.availableBytes) && root.availableBytes < 32 * 1048576) issues.push('Low rescue memory');
  if (menu?.available && menu.valid === false) issues.push('Boot menu needs attention');
  const state = issues.length ? 'warn' : 'ok';
  return `<section class="card panel health-card"><div class="card-head"><h2>System health</h2><span class="tag ${state === 'warn' ? 'warn' : 'ok'}">${state === 'warn' ? 'Attention' : 'Nominal'}</span></div>
    <div class="health-row"><span>Uptime</span><strong>${uptimeText(health.uptimeSeconds)}</strong></div>
    <div class="health-row"><span>Load</span><strong>${load.length ? load.map(value => Number(value).toFixed(2)).join(' · ') : 'Unknown'}</strong></div>
    <div class="health-row"><span>Memory</span><strong>${memory ? `${shortBytes(memory.totalBytes - memory.availableBytes)} / ${shortBytes(memory.totalBytes)}` : 'Unknown'}</strong></div>
    <div class="health-row"><span>Rescue RAM free</span><strong>${root ? shortBytes(root.availableBytes) : 'Unknown'}</strong></div>
    ${Number.isFinite(health.temperatureC) ? `<div class="health-row"><span>Temperature</span><strong>${health.temperatureC.toFixed(1)} °C</strong></div>` : ''}
    <div class="health-row"><span>Boot menu</span><strong>${menu?.available ? menu.valid ? `${menu.count} entries · ${menu.timeout}s` : 'Invalid' : 'Not available'}</strong></div>
    ${issues.length ? `<p class="warning small">${issues.map(escape).join(' · ')}</p>` : ''}
    ${showLink ? '<div class="actions"><a class="button secondary" href="#health">Open system</a></div>' : ''}</section>`;
}
function networkTestCard() {
  if (!capable('networkTest')) return '';
  return `<section class="card panel"><h2>Network tests</h2><p class="muted small">Check the local gateway and the full DNS/HTTPS path. The hotspot has no Internet uplink.</p><div class="actions"><button class="secondary" data-action="network-test" data-target="gateway"${disabled(demo)}>Test gateway</button><button class="secondary" data-action="network-test" data-target="internet"${disabled(demo)}>Test Internet</button></div></section>`;
}
const back = () => '<a class="back" href="#home">← Back to overview</a>';
function notify(message) {
  clearTimeout(noticeTimer);
  const notice = document.querySelector('#notice');
  if (!notice) return;
  notice.textContent = message;
  noticeTimer = setTimeout(() => { notice.textContent = ''; }, 7000);
}
function intro(kicker, title, copy) {
  return `<div class="intro"><span class="eyebrow">${kicker}</span><h1>${title}</h1><p class="muted">${copy}</p></div>`;
}
function wifiCard() {
  const wifi = recoveryWifi(device.wifi);
  if (!wifi) return '';
  const labels = {starting:'Starting...', ready:'Ready', unavailable:'Unavailable', failed:'Could not start'};
  const refresh = '<button type="button" class="secondary" data-action="refresh">Refresh network status</button>';
  if (wifi.ready && wifi.mode === 'sta') {
    const url = `http://${wifi.address}/`;
    return `<section class="card panel recovery-wifi"><h2>Home Wi-Fi</h2><div class="row"><strong>Status</strong><span>Connected</span></div><div class="row"><strong>Network</strong><span class="wifi-value">${escape(wifi.ssid)}</span></div><div class="row"><strong>Web address</strong><span><a href="${escape(url)}">${escape(url)}</a>${copyButton(url, 'Copy the rescue address')}</span></div><div class="wifi-share">${qrMarkup(url, 'QR code for the rescue address')}<p class="small muted">Scan to open this rescue console from another device on the home network.</p></div><p class="hint">This rescue interface is reachable by every device on your home network. Telnet and FTP are disabled in this mode.</p><div class="actions"><button class="secondary" data-action="wifi-ap">Use ODR hotspot</button><button class="secondary" data-action="wifi-forget">Forget network</button></div><p class="small muted">Returning to the hotspot closes this page. Reconnect to the ODR Wi-Fi shown on your TV.</p></section>`;
  }
  if (wifi.mode === 'setup') {
    return `<section class="card panel recovery-wifi"><h2>Recovery Wi-Fi</h2><p>Wi-Fi setup is running on the TV. Choose your home network and enter its password with the remote; the TV shows the web address once the connection is ready.</p><p class="small muted">${escape(wifi.message || 'Waiting for a network.')}</p><div class="actions"><button class="secondary" data-action="wifi-ap"${disabled(demo || device.readOnly)}>Start ODR hotspot</button>${refresh}</div></section>`;
  }
  if (wifi.ready) {
    const url = `http://${wifi.address}/`;
    return `<section class="card panel recovery-wifi"><h2>Recovery Wi-Fi</h2><div class="row"><strong>Status</strong><span>Ready</span></div><p>Connect your phone or computer to this network, then open the address below.</p><div class="row"><strong>SSID</strong><span class="wifi-value">${escape(wifi.ssid)}${copyButton(wifi.ssid, 'Copy the hotspot name')}</span></div><div class="row"><strong>Password</strong><span class="wifi-value">${escape(wifi.password)}${copyButton(wifi.password, 'Copy the hotspot password')}</span></div><div class="row"><strong>Web address</strong><span><a href="${escape(url)}">${escape(url)}</a>${copyButton(url, 'Copy the hotspot address')}</span></div><div class="wifi-share">${qrMarkup(wifiQrText(wifi.ssid, wifi.password), 'QR code with the hotspot Wi-Fi details')}<p class="small muted">Scan to join the hotspot and open the rescue console.</p></div><p class="hint">This hotspot gives local access to ODR and has no Internet connection. Connect the receiver to your home Wi-Fi below for online image downloads.</p><p class="small muted">If your phone reports no Internet connection, choose to stay connected. The hotspot password may change after restarting ODR.</p>${refresh}</section>
      <section class="card panel recovery-wifi"><h2>Home Wi-Fi</h2><p>Leave the hotspot and join your router instead. The receiver then has Internet access for image downloads.</p><form id="wifi-form"><label class="form-row">Network name<input name="ssid" maxlength="32" autocomplete="off" required></label><label class="form-row">Password<input name="psk" type="password" maxlength="63" minlength="8" autocomplete="off" required></label><p class="warning">The hotspot stops while ODR connects, so this page disconnects. Find the new address on your TV. Telnet and FTP are disabled on the home network.</p><div class="actions"><button${disabled(demo || device.readOnly)}>Connect to home Wi-Fi</button>${refresh}</div></form></section>`;
  }
  return `<section class="card panel recovery-wifi"><h2>Recovery Wi-Fi</h2><div class="row"><strong>Status</strong><span>${labels[wifi.state] || 'Unavailable'}</span></div><p class="muted">${escape(wifi.message || 'Recovery Wi-Fi is not ready.')}</p><div class="actions"><button class="secondary" data-action="wifi-ap"${disabled(demo || device.readOnly)}>Start ODR hotspot</button>${refresh}</div></section>`;
}
function slotCards(operation) {
  return `<div class="slots">${orderedSlots(device.slots).map(slot => `<div class="slot${selectedSlot === slot.id ? ' selected' : ''}"><span class="slot-number">${slot.number}</span><div class="slot-copy"><strong>${escape(slot.name)}</strong><small>${escape(slot.size)}${slot.active ? ' · Currently running' : ''}</small></div><button class="secondary" data-action="${operation}" data-id="${escape(slot.id)}"${disabled(operation === 'boot' ? !capable('boot') || !slot.bootable : !capable('flash') || slot.readOnly)}>${operation === 'boot' ? 'Start' : selectedSlot === slot.id ? 'Selected' : 'Select'}</button></div>`).join('') || '<p class="muted">No unambiguous image slots detected.</p>'}</div>`;
}
function home() {
  if(device.bootProfile==='sd-recovery') {
    main.innerHTML = `${intro('Recovery SD','Your recovery system is ready.','Internal storage is not mounted automatically.')}<div class="card panel"><h2>Internal eMMC</h2><p><strong>${escape(storageLabel(device))}</strong></p><div class="actions"><a class="button" href="#gpt">Open GPT recovery</a><a class="button secondary" href="#maintenance">Maintenance</a><button class="secondary" data-action="shutdown"${disabled(!capable('shutdown'))}>Shut down</button></div></div>${hardware()}`;
    return;
  }
  if(device.bootProfile==='internal' && device.layout==='legacy') {
    const target=legacyTarget(device);
    main.innerHTML=`${intro('Internal rescue · Legacy / MBR','Install an image.','This receiver has one internal image. Upload an image or choose one from the online catalogue.')}<div class="grid"><article class="card task"><h2>Upload an image</h2><p>Choose an image file from your computer.</p><button data-action="upload"${disabled(!target)}>Choose file</button></article><article class="card task"><h2>Download an image</h2><p>Choose an image for this receiver.</p><button data-action="download"${disabled(!target)}>Browse images</button></article></div><div class="card panel"><h2>Internal image</h2><p>${!target?'The internal image destination could not be verified.':target.bootable?'The installed image is ready to start.':'No verified bootable image detected.'}</p>${target?.bootable?'<button data-action="boot" data-id="dreambox-rootfs">Start internal image</button>':''}</div>${hardware()}`;
    return;
  }
  main.innerHTML = `${intro('Rescue console','Your Dreambox. Your next boot.','Start an installed image or install a new one. The receiver stays in rescue until you choose a slot.')}
    <div class="device-strip"><div><strong>${escape(device.modelLabel)}</strong><span>${escape(device.version)}</span></div><div><strong>${device.layout === 'gpt' ? 'GPT' : device.layout === 'legacy' ? 'Legacy' : 'Unknown layout'}</strong><span>${device.slots.length} detected slots</span></div><div><span>${escape(device.address)}</span></div></div>
    <div class="workspace">
      <div class="workspace-main">
        <div class="grid"><article class="card task featured"><span class="icon" aria-hidden="true">↗</span><h2>Start a slot</h2><p>Boot an image already installed on your box.</p><button data-action="show-slots">Choose image</button></article><article class="card task"><span class="icon" aria-hidden="true">↑</span><h2>Upload an image</h2><p>Transfer an image file from your computer to the box.</p><button class="secondary" data-action="upload"${disabled(!capable('upload'))}>Choose file</button></article><article class="card task"><span class="icon" aria-hidden="true">↓</span><h2>Download an image</h2><p>Download and install an image from the online catalogue.</p><button class="secondary" data-action="download"${disabled(!capable('ota'))}>Browse images</button></article></div>
        <section id="installed"><div class="section-head"><h2>Installed images</h2><span class="tag neutral">${orderedSlots(device.slots).length} Slots</span></div>${slotCards('boot')}</section>
      </div>
      <aside class="workspace-rail"><div id="rail-status"></div>${healthCard()}${hardware()}</aside>
    </div>`;
}
function steps() {
  return `<ol class="steps" aria-label="Installation steps">${['Load image',legacyTarget(device)?'Internal image':'Choose destination','Review & install'].map((label,index)=>`<li${currentStep===index+1?' class="active" aria-current="step"':''}><b>0${index+1}</b>${label}</li>`).join('')}</ol>`;
}
function cataloguePage() {
  const entries=demo ? demoCatalog.filter(entry=>entry.models.includes(device.model)) : catalogue;
  const description=demo ? '<p class="hint">Sample catalogue for this preview.</p>' : '<p class="small muted">Sources from oe-alliance/bootmenu for this Dreambox model.</p>';
  let content;
  if(catalogueError)content=`<p class="warning">${escape(catalogueError)}</p><button data-action="download">Retry</button>`;
  else if(!entries)content='<p role="status">Loading the image catalogue…</p>';
  else if(!entries.length)content='<p>No images are listed for this model.</p>';
  else content=`<form id="catalog-form"><div class="catalog">${entries.map((entry,index)=>`<label><input type="radio" name="catalog" value="${escape(entry.id)}"${index===0?' checked':''}><span><strong>${escape(entry.name.replaceAll('_',' '))}</strong>${entry.version ? `<small>${escape(entry.version)}</small>` : ''}</span></label>`).join('')}</div><div class="actions"><button>${demo ? 'Preview download selection' : 'Download image'}</button></div></form>`;
  return `<div class="card"><h2>Find a new image</h2><p class="muted">Choose the slot after the download and image checks are complete.</p>${description}${content}</div>`;
}
function unavailable(title) {
  main.innerHTML = `${back()}<div class="card panel"><h1>${escape(title)}</h1><p>This action is currently unavailable.</p></div>`;
}
function install() {
  if (!demo && !capable(source === 'download' ? 'ota' : 'upload')) return unavailable('Install an image');
  let body;
  if (currentStep === 1) {
    body = source === 'upload'
      ? `<div class="card"><h2>Image from your computer</h2><p class="muted">Load the file first. Choose the destination slot in the next step.</p><label class="dropzone"><strong>Choose file</strong><span class="muted">Modern community images and legacy DreamOS images</span><input id="image-file" type="file" accept=".tar,.xz,.bz2,.gz,.zip" aria-label="Choose an image file"${disabled(!capable('upload'))}></label><p class="small muted">${demo ? 'This preview uses the file selection only. It does not transfer or validate the image.' : 'ZIP packages and compressed root filesystem archives are checked before choosing a slot.'}</p></div>`
      : cataloguePage();
  } else if (currentStep === 2) {
    body = `<div class="summary"><strong>${escape(image.name)}</strong><p class="small">${demo ? 'Selected for preview' : 'Image checked'} · ${escape(device.modelLabel)} · ${image.profile === 'legacy' ? 'DreamOS' : 'Modern'}</p></div><h2>Where should the image go?</h2><p class="muted">Only the selected slot will be replaced. Other images remain unchanged.</p>${slotCards('select-slot')}<div class="actions">${capable('library')?`<button class="secondary" data-action="library-save"${disabled(demo)}>Save to library</button>`:''}<button class="secondary" data-action="image-back">Different image</button><button data-action="review"${disabled(!selectedSlot)}>Review selection</button></div>`;
  } else {
    const slot = requireSlot(device, selectedSlot, 'flash');
    body = `<div class="card"><h2>Review your selection</h2><div class="row"><span class="muted">Image</span><strong>${escape(image.name)}</strong></div><div class="row"><span class="muted">Destination</span><strong>${legacyTarget(device)?'Internal image':`Slot ${slot.number} · ${escape(slot.name)}`}</strong></div><div class="warning">${legacyTarget(device)?'Installation replaces the internal image and its settings. The data and recovery partitions are preserved.':`Installation replaces the current image and settings in slot ${slot.number}.`}</div><label class="check"><input id="overwrite-check" type="checkbox">${legacyTarget(device)?'I want to replace the internal image.':`I want to overwrite slot ${slot.number} only.`}</label><div class="actions">${legacyTarget(device)?'<button class="secondary" data-action="image-back">Different image</button>':'<button class="secondary" data-action="slot-back">Different slot</button>'}${capable('library')?`<button class="secondary" data-action="library-save"${disabled(demo)}>Save to library</button>`:''}<button data-action="flash-plan"${disabled(!capable('flash'))}>${demo ? 'Preview plan' : 'Install image'}</button></div><div id="plan-result" aria-live="polite"></div></div>`;
  }
  main.innerHTML = `${back()}${intro('Install an image',legacyTarget(device) ? 'Install the internal image.' : source === 'upload' ? 'Your image. Your slot.' : 'Find a new image.',legacyTarget(device)?'Load the image and confirm installation.':'Load the file, choose a slot, review your selection.')}<section class="panel">${steps()}${body}</section>`;
}
function maintenance() {
  main.innerHTML = `${back()}${intro('Maintenance','Prepare and recover your box.','Update firmware, prepare recovery media and manage the storage layout.')}
    <div class="maintenance"><article class="card"><span class="icon" aria-hidden="true">↔</span><h2>Ethernet settings</h2><p>Choose the link speed or use automatic fallback if DHCP is unavailable.</p><button class="secondary" data-action="network">Network settings</button></article><article class="card"><span class="icon" aria-hidden="true">↻</span><h2>Device firmware</h2><p>Update Open Dream Rescue, the bootloader and the front processor.</p><button class="secondary" data-action="firmware">View firmware</button></article><article class="card"><span class="icon" aria-hidden="true">▤</span><h2>Recovery SD card</h2><p>Create a dedicated Recovery SD that starts ODR independently of internal storage.</p><button class="secondary" data-action="sd">Prepare SD card</button></article>${device.bootProfile === 'sd-recovery' ? '<article class="card"><span class="icon" aria-hidden="true">⊞</span><h2>Storage & image slots</h2><p>Check the current partition table, including a GPT that needs repair.</p><button class="secondary" data-action="gpt">Open GPT recovery</button></article>' : ''}<article class="card"><span class="icon" aria-hidden="true">↥</span><h2>Backups & diagnostics</h2><p>Save an installed image or its settings to your computer.</p><button class="secondary" data-action="backup">Create a backup</button></article><article class="card"><span class="icon" aria-hidden="true">▤</span><h2>Image library</h2><p>Keep checked images on the data partition and install them later without a download.</p><a class="button secondary" href="#library">Open image library</a></article><article class="card"><span class="icon" aria-hidden="true">♥</span><h2>System health</h2><p>Check memory, uptime, the boot menu and the network path.</p><a class="button secondary" href="#health">Open system</a></article><article class="card"><span class="icon" aria-hidden="true">▦</span><h2>Boot menu</h2><p>Review the U-Boot menu, change its default entry or edit the raw configuration.</p><a class="button secondary" href="#bootmenu">Edit boot menu</a></article><article class="card"><span class="icon" aria-hidden="true">▣</span><h2>TV screen & remote</h2><p>See the framebuffer and send a remote button from this browser.</p><a class="button secondary" href="#tv">Open TV tools</a></article><article class="card"><span class="icon" aria-hidden="true">✚</span><h2>Support bundle</h2><p>Collect logs, network state and versions into one download for support.</p><a class="button secondary" href="#support">Create support bundle</a></article></div>
    ${demo ? '<details class="hint"><summary>Preview scenarios</summary><div class="actions"><button class="secondary" data-action="scenario-gpt">GPT · 6 Slots</button><button class="secondary" data-action="scenario-legacy">Legacy</button><button class="secondary" data-action="toggle-sd">Insert/remove sample SD</button></div></details>' : ''}`;
}
function healthPage() {
  const network = device.hardware?.network || [];
  const storage = device.hardware?.storage || [];
  const menu = device.bootMenu;
  main.innerHTML = `${back()}${intro('System · Health','Know the state of the rescue.','Read-only checks for memory, storage, the boot menu and the network.')}
    <div class="grid health-grid"><div>${healthCard(false)}</div>${networkTestCard()}<section class="card panel"><h2>Quick actions</h2><div class="actions vertical"><a class="button secondary" href="#support">Create support bundle</a><a class="button secondary" href="#bootmenu">Review boot menu</a><a class="button secondary" href="#tv">Open TV tools</a><a class="button secondary" href="#library">Open library</a><a class="button secondary" href="#history">Operation history</a></div><p class="small muted"><a href="./cgi-bin/diagnostics.cgi">Open live text diagnostics</a></p></section></div>
    <section class="card panel"><h2>Network interfaces</h2>${network.length ? network.map(item => `<div class="row"><div><strong>${item.wireless ? 'WLAN' : 'LAN'} · ${escape(item.name)}</strong><small>${escape(item.state)}${item.name === 'eth0' && device.ethernet?.speed ? ` · ${device.ethernet.speed} Mbit/s` : ''}</small></div><span>${escape(item.mac)}<br>${item.addresses.map(escape).join('<br>') || 'No IP address'}</span></div>`).join('') : '<p class="muted">No network interface was reported.</p>'}</section>
    <section class="card panel"><h2>Storage</h2>${storage.length ? storage.map(item => `<div class="row"><strong>${item.type === 'MMC' ? 'eMMC' : 'SD card'}</strong><span>${escape(item.name || item.id)} · ${bytes(item.bytes)}</span></div>`).join('') : '<p class="muted">No storage device was reported.</p>'}<div class="row"><strong>Boot menu</strong><span>${menu?.available ? menu.valid ? `${menu.count} entries, default ${menu.default + 1}, timeout ${menu.timeout}s` : 'Invalid configuration' : 'No internal menu snapshot'}</span></div></section>
    ${hardware()}`;
}
function historyPage() {
  if (demo || !capable('history')) return unavailable('Operation history');
  main.innerHTML = `${back()}${intro('System · History','Recent operations.','The last recovery summaries are kept on the data partition, so they survive a rescue restart. Full job logs remain in RAM only.')}
    <section class="card panel"><div class="card-head"><h2>Recent operations</h2><span class="tag neutral" id="history-count">Loading…</span></div><div id="history-list" role="status"><p class="loading">Reading operation history…</p></div></section>`;
  void loadHistory();
}
async function loadHistory() {
  const list = document.querySelector('#history-list');
  try {
    const response = await fetch('./cgi-bin/api.cgi?action=history', {cache:'no-store',signal:AbortSignal.timeout(20000)});
    const result = await response.json();
    if (!response.ok || !Array.isArray(result.entries)) throw Error(result.error || 'Operation history is unavailable.');
    const count = document.querySelector('#history-count');
    if (count) count.textContent = `${result.entries.length} entries`;
    if (!list) return;
    if (!result.entries.length) { list.innerHTML = '<p class="muted">No operations have been recorded yet.</p>'; return; }
    list.innerHTML = `<div class="library-list">${result.entries.slice().reverse().map(entry => `<div class="library-row"><div class="library-copy"><strong>${escape(entry.action)}</strong><small>${escape(entry.time)} · ${escape(entry.target || 'no target')}</small></div><span class="tag ${entry.state === 'failed' ? 'warn' : entry.state === 'complete' ? 'ok' : 'neutral'}">${escape(entry.state)}</span></div>`).join('')}</div>`;
  } catch (error) {
    if (list) list.innerHTML = `<p class="warning">${escape(error.message)}</p>`;
  }
}
function libraryPage() {
  if (demo || !capable('library')) return unavailable('Image library');
  main.innerHTML = `${back()}${intro('Maintenance · Library','Keep checked images and backups ready.','Save checked images on the internal data partition and download or restore a backup without another transfer. The data partition is mounted only for the library operation.')}
    <section class="card panel"><div class="card-head"><h2>Saved images</h2><span class="tag neutral" id="library-count">Loading…</span></div><div id="library-list" role="status"><p class="loading">Reading the image library…</p></div></section>
    <section class="card panel"><div class="card-head"><h2>Saved backups</h2><span class="tag neutral" id="backup-count">Loading…</span></div><div id="backup-list" role="status"><p class="loading">Reading the backup library…</p></div></section>
    <section class="card panel"><h2>How it works</h2><p class="muted small">Only checked image components and completed backups are saved. Each component is verified before it is used again. A saved image still needs enough free rescue RAM when you select <strong>Install</strong>.</p><p class="small muted">A full-image restore reformats the selected slot. A settings restore keeps the image and overwrites only the saved settings. A recovery SD remains a good precaution.</p></section>`;
  void loadLibrary();
  void loadBackups();
}
async function loadLibrary() {
  const list = document.querySelector('#library-list');
  try {
    const response = await fetch('./cgi-bin/api.cgi?action=library', {cache:'no-store',signal:AbortSignal.timeout(20000)});
    const result = await response.json();
    if (!response.ok || !Array.isArray(result.entries)) throw Error(result.error || 'The image library is unavailable.');
    const count = document.querySelector('#library-count');
    if (count) count.textContent = `${result.entries.length} saved`;
    if (!list) return;
    if (!result.entries.length) { list.innerHTML = '<p class="muted">No images are saved yet. After an upload or download is checked, use <strong>Save to library</strong>.</p>'; return; }
    list.innerHTML = `<div class="library-list">${result.entries.map(entry => `<div class="library-row"><div class="library-copy"><strong>${escape(entry.name)}</strong><small>${escape(entry.model === 'one' ? 'Dreambox One' : 'Dreambox Two')} · ${entry.profile === 'legacy' ? 'DreamOS' : 'Modern'} · ${shortBytes(entry.bytes)}${entry.created ? ' · ' + new Date(entry.created * 1000).toLocaleDateString() : ''}</small></div><div class="library-actions"><button class="secondary" data-action="library-use" data-id="${escape(entry.id)}"${disabled(demo || device.readOnly)}>Install</button><button class="secondary danger-text" data-action="library-delete" data-id="${escape(entry.id)}"${disabled(demo || device.readOnly)}>Delete</button></div></div>`).join('')}</div>`;
  } catch (error) {
    if (list) list.innerHTML = `<p class="warning">${escape(error.message)}</p>`;
  }
}
async function loadBackups() {
  const list = document.querySelector('#backup-list');
  if (!capable('backupLibrary')) {
    if (list) list.innerHTML = '<p class="muted">The backup library is not available in this rescue session.</p>';
    return;
  }
  try {
    const response = await fetch('./cgi-bin/api.cgi?action=backup-library', {cache:'no-store',signal:AbortSignal.timeout(20000)});
    const result = await response.json();
    if (!response.ok || !Array.isArray(result.entries)) throw Error(result.error || 'The backup library is unavailable.');
    const count = document.querySelector('#backup-count');
    if (count) count.textContent = `${result.entries.length} saved`;
    if (!list) return;
    if (!result.entries.length) { list.innerHTML = '<p class="muted">No backups are saved yet. Create one in Maintenance → Backups &amp; diagnostics.</p>'; return; }
    const slots = orderedSlots(device.slots).filter(slot => !slot.readOnly);
    list.innerHTML = `<div class="library-list">${result.entries.map(entry => { const targetSlots = entry.slot ? slots.filter(slot => (slot.targetId || slot.id) === entry.slot) : slots; return `<div class="library-row backup-row"><div class="library-copy"><strong>${escape(entry.name)}</strong><small>${entry.kind === 'image' ? 'Full image' : 'Settings only'} · ${escape(entry.model === 'one' ? 'Dreambox One' : 'Dreambox Two')}${entry.slot ? ' · ' + escape(entry.slot) : ''} · ${shortBytes(entry.bytes)}${entry.created ? ' · ' + new Date(entry.created * 1000).toLocaleDateString() : ''}</small></div><div class="library-actions backup-actions"><a class="button secondary" href="./cgi-bin/api.cgi?action=backup-library-file&amp;id=${encodeURIComponent(entry.id)}" download>Download</a>${targetSlots.length ? `<select data-backup-slot="${escape(entry.id)}" aria-label="Destination slot for ${escape(entry.name)}">${targetSlots.map(slot => `<option value="${escape(slot.targetId || slot.id)}">Slot ${slot.number} · ${escape(slot.name)}</option>`).join('')}</select><button class="secondary" data-action="backup-restore" data-id="${escape(entry.id)}" data-kind="${escape(entry.kind)}"${disabled(demo || device.readOnly)}>Restore</button>` : ''}<button class="secondary danger-text" data-action="backup-library-delete" data-id="${escape(entry.id)}"${disabled(demo || device.readOnly)}>Delete</button></div></div>`; }).join('')}</div>`;
  } catch (error) {
    if (list) list.innerHTML = `<p class="warning">${escape(error.message)}</p>`;
  }
}
function supportPage() {
  if (!capable('support')) return unavailable('Support bundle');
  main.innerHTML = `${back()}${intro('System · Support','One file for a useful report.','The bundle contains versions, kernel messages, network state, the boot menu and recent ODR logs. It never contains image contents.')}
    <div class="grid support-grid"><section class="card panel"><h2>Included</h2><ul class="checklist"><li>ODR, kernel, model and boot-profile versions</li><li>Memory, mounts, partitions and network configuration</li><li>Boot menu summary and U-Boot configuration snapshot</li><li>Recent boot, network, Wi-Fi, UI and lighttpd logs</li><li>Kernel messages and the last <code>dmesg</code> output</li></ul><p class="small muted">The hotspot password is redacted. The bundle is kept in rescue RAM and replaced by the next bundle. Download it before restarting.</p></section><section class="card panel"><h2>Create the bundle</h2><p>Review the download before sending it to a support channel. Treat it as personal data: it contains your network names and addresses.</p><div class="actions"><button data-action="create-support"${disabled(demo)}>Create support bundle</button><a class="button secondary" href="./cgi-bin/diagnostics.cgi" target="_blank" rel="noopener">Live diagnostics</a></div><div id="support-result" role="status"></div>${demo ? '<p class="small muted">Preview only: bundle creation is disabled.</p>' : ''}</section></div>
    <section class="card panel"><h2>Other diagnostics</h2><p>The text diagnostics page is always available and never writes to storage. Use it for a quick copy/paste when a full archive is not needed.</p><p class="small muted"><code>/cgi-bin/diagnostics.cgi</code></p></section>`;
}
function tvPage() {
  const remote = !demo && capable('remote'), shot = !demo && capable('screenshot');
  main.innerHTML = `${back()}${intro('System · Television','See and steer the rescue.','A read-only framebuffer snapshot and a virtual remote for the HDMI interface. The TV keeps ownership of every confirmation.')}
    <div class="grid tv-grid"><section class="card panel"><div class="card-head"><h2>TV screen</h2><span class="tag neutral">${shot ? 'Live' : 'Unavailable'}</span></div>${shot ? `<img id="tv-shot" class="tv-shot" src="./cgi-bin/api.cgi?action=screenshot&amp;t=${screenshotNonce}" alt="Current Open Dream Rescue television screen"><div class="actions"><button class="secondary" data-action="tv-refresh">Refresh screen</button></div>` : '<p class="warning">The framebuffer is not available in this rescue session.</p>'}</section>
    <section class="card panel"><h2>Virtual remote</h2><p class="muted small">Buttons act on the same focus and confirmation rules as the physical remote. OK never repeats.</p><div class="remote-pad"><button class="secondary" data-action="remote" data-key="up"${disabled(!remote)} aria-label="Up">↑</button><button class="secondary" data-action="remote" data-key="left"${disabled(!remote)} aria-label="Left">←</button><button data-action="remote" data-key="ok"${disabled(!remote)}>OK</button><button class="secondary" data-action="remote" data-key="right"${disabled(!remote)} aria-label="Right">→</button><button class="secondary" data-action="remote" data-key="down"${disabled(!remote)} aria-label="Down">↓</button><button class="secondary" data-action="remote" data-key="back"${disabled(!remote)}>Back</button><button class="secondary" data-action="remote" data-key="info"${disabled(!remote)}>Info</button></div><p class="small muted" id="remote-status">Ready.</p></section></div>`;
}
function menuParts(value) {
  const lines = String(value ?? '').replace(/\r\n?/g, '\n').split('\n');
  const top = [], sections = [];
  let current = null;
  for (const line of lines) {
    if (/^\s*\[[^\]]+\]\s*$/.test(line)) {
      current = {title: line.trim().slice(1, -1), lines: [line]};
      sections.push(current);
    } else if (current) current.lines.push(line);
    else top.push(line);
  }
  return {top, sections};
}
function menuCompose(parts) {
  return [...parts.top, ...parts.sections.flatMap(section => section.lines)].join('\n').replace(/\n{3,}/g, '\n\n').replace(/\s+$/, '') + '\n';
}
function menuDefault(parts) {
  for (const line of parts.top) {
    const match = line.match(/^\s*default\s*=\s*(\d+)\s*$/);
    if (match) return Number(match[1]);
  }
  return 0;
}
function menuSetDefault(parts, index) {
  let found = false;
  parts.top = parts.top.map(line => {
    if (/^\s*default\s*=/.test(line)) { found = true; return `default=${index}`; }
    return line;
  });
  if (!found) parts.top.unshift(`default=${index}`);
}
async function fetchMenuText() {
  const response = await fetch('./cgi-bin/api.cgi?action=menu', {cache:'no-store'});
  const result = await response.json();
  if (!response.ok || typeof result.text !== 'string') throw Error(result.error || 'The boot menu could not be read.');
  return result.text;
}
async function editMenu(operation, index) {
  try {
    if (menuDraft === null) menuDraft = await fetchMenuText();
    const parts = menuParts(menuDraft);
    if (index < 0 || index >= parts.sections.length) throw Error('That menu entry no longer exists. Reload the menu.');
    if (operation === 'default') {
      menuSetDefault(parts, index);
    } else if (operation === 'up' || operation === 'down') {
      const target = operation === 'up' ? index - 1 : index + 1;
      if (target < 0 || target >= parts.sections.length) return;
      const current = menuDefault(parts);
      [parts.sections[index], parts.sections[target]] = [parts.sections[target], parts.sections[index]];
      if (current === index) menuSetDefault(parts, target);
      else if (current === target) menuSetDefault(parts, index);
    } else if (operation === 'rename') {
      const title = await askText('Rename boot entry', 'Use a short name without square brackets. It is written only to the boot menu.', parts.sections[index].title, 'Rename');
      if (title === null) return;
      if (!title || /[\[\]]/.test(title)) throw Error('Enter a non-empty title without square brackets.');
      parts.sections[index].title = title;
      parts.sections[index].lines[0] = `[${title}]`;
    } else if (operation === 'delete') {
      if (parts.sections.length <= 1) throw Error('The boot menu needs at least one entry.');
      if (!await confirm('Delete this boot entry?', `Remove "${parts.sections[index].title}" from the boot menu? The installed image stays on disk.`, 'Delete entry')) return;
      const current = menuDefault(parts);
      parts.sections.splice(index, 1);
      let next = current;
      if (index < current) next--;
      if (index === current || next >= parts.sections.length) next = 0;
      menuSetDefault(parts, Math.max(0, next));
    } else throw Error('Unsupported menu edit.');
    menuDraft = menuCompose(parts);
    const area = document.querySelector('#menu-text');
    if (area) { area.value = menuDraft; area.disabled = false; }
    notify('Menu changed locally. Review it, then press Save boot menu.');
  } catch (error) { notify(error.message); }
}
function bootMenuPage() {
  const menu = device.bootMenu;
  if (!capable('menuEdit') || !menu) return unavailable('Boot menu editor');
  const entries = menu.available && Array.isArray(menu.entries) ? menu.entries : [];
  if (demo && menuDraft === null) menuDraft = `default=${menu.default || 0}\ntimeout=${menu.timeout || 5}\n${entries.map(entry => `[${entry.title}]\ncmd=ext4load mmc 1:${entry.partition || 5} 1080000 /boot/kernel.img;bootm 1080000;\narg=\${bootargs} root=/dev/mmcblk0p${entry.partition || 5} rootwait rw\n`).join('')}`;
  const ready = menu.available && menu.valid;
  main.innerHTML = `${back()}${intro('System · Boot menu','Control the first menu.','The first bootable image is the default. Use the row buttons for the common changes, or edit the raw U-Boot configuration for custom entries. ODR validates every save and keeps a copy of the previous menu.')}
    <div class="grid menu-grid"><section class="card panel"><div class="card-head"><h2>Current menu</h2><span class="tag ${ready ? 'ok' : 'warn'}">${ready ? `${menu.count} entries` : menu.available ? 'Invalid' : 'Not available'}</span></div>${menu.available && menu.error ? `<p class="warning">${escape(menu.error)}</p>` : ''}${entries.length ? `<div class="menu-list">${entries.map((entry, index) => `<div class="menu-entry"><span class="slot-number">${index + 1}</span><div class="menu-entry-copy"><strong>${escape(entry.title)}</strong><small>${entry.recovery ? 'Dreambox Recovery' : entry.partition ? `/dev/mmcblk0p${entry.partition}` : 'Custom entry'}${entry.default ? ' · default' : ''}</small></div><div class="menu-entry-actions"><button type="button" class="secondary menu-mini" data-action="menu-default" data-index="${index}"${entry.default ? ' disabled title="Already the default"' : ''}>Default</button><button type="button" class="secondary menu-mini" data-action="menu-up" data-index="${index}"${index === 0 ? ' disabled' : ''} aria-label="Move up">↑</button><button type="button" class="secondary menu-mini" data-action="menu-down" data-index="${index}"${index === entries.length - 1 ? ' disabled' : ''} aria-label="Move down">↓</button><button type="button" class="secondary menu-mini" data-action="menu-rename" data-index="${index}">Rename</button><button type="button" class="secondary menu-mini danger-text" data-action="menu-delete" data-index="${index}">Delete</button></div></div>`).join('')}</div>` : '<p class="muted">No boot menu snapshot is available. Use Repair boot menu to rebuild it from the installed images.</p>'}<div class="actions"><button class="secondary" data-action="menu-preview">Repair boot menu</button></div></section>
    <section class="card panel"><h2>Raw configuration</h2><p class="muted small">Advanced: one <code>[title]</code> section per entry, exactly one <code>cmd=</code> line in each. Default and timeout are checked before writing.</p><form id="menu-form"><label class="form-row">bootconfig.txt<textarea id="menu-text" name="text" rows="18" spellcheck="false" disabled placeholder="Loading the boot menu...">${menuDraft === null ? '' : escape(menuDraft)}</textarea></label><div class="actions"><button${disabled(demo || !ready)}>Save boot menu</button><button type="button" class="secondary" data-action="menu-reload">Reload</button></div></form><p class="warning">Saving changes the startup menu. The installed images are not modified. Keep a recovery SD ready.</p></section></div>`;
  if (!demo) void loadMenuText();
}
async function loadMenuText() {
  try {
    menuDraft = await fetchMenuText();
    const area = document.querySelector('#menu-text');
    if (area) { area.value = menuDraft; area.disabled = false; }
  } catch (error) {
    const area = document.querySelector('#menu-text');
    if (area) { area.placeholder = error.message; area.disabled = true; }
  }
}
function networkPage() {
  const link=device.ethernet || {mode:'auto',speed:0,duplex:'',fallback:''};
  const lan=device.hardware?.network?.find(item=>item.name==='eth0');
  const modes=[['auto','Automatic'],['100','100 Mbit/s'],['1000','1000 Mbit/s']];
  main.innerHTML=`${back()}${intro('Maintenance · Network','Ethernet settings','Use 100 Mbit/s if a gigabit link causes slow transfers or connection problems.')}<form id="network-form" class="card panel"><div class="row"><strong>Current link</strong><span>${link.speed?`${link.speed} Mbit/s · ${escape(link.duplex)} duplex`:'No Ethernet link'}</span></div><div class="row"><strong>IP address</strong><span>${lan?.addresses?.map(escape).join('<br>') || 'Waiting for a network address'}</span></div><label class="form-row">Link speed<select name="link-mode">${modes.map(([value,label])=>`<option value="${value}"${link.mode===value?' selected':''}>${label}</option>`).join('')}</select></label><p class="hint">Automatic tries 100 Mbit/s once if no DHCP address is received within 60 seconds. Manual selection disables this fallback. Settings apply until the next rescue restart.</p>${link.fallback==='100'?'<p class="hint">Automatic fallback to 100 Mbit/s is active.</p>':link.fallback==='attempted'?'<p class="warning">Automatic fallback could not be applied. Try selecting a link speed manually.</p>':''}<p class="small muted">Applying a setting may briefly interrupt the connection. If the IP address changes, use the address shown on your TV.</p><div class="actions"><button${disabled(demo || device.readOnly)}>Apply settings</button><button type="button" class="secondary" data-action="refresh">Refresh</button></div></form>`;
}
function firmware() {
  if (!demo) {
    if (!capable('firmware')) return unavailable('Device firmware');
    const entries=firmwareCatalog || [];
    const names={rescue:'Open Dream Rescue',bootloader:'Bootloader',frontprocessor:'Front processor'};
    const isInstalled=entry=>entry.type==='rescue'?rescueOffer?.entries[0]?.sha256===entry.sha256 && rescueOffer.installed:entry.type==='frontprocessor'?entry.version===device.firmware.frontprocessor:!!device.firmware.bootloaderSha256 && entry.sha256===device.firmware.bootloaderSha256;
    const firmwareName=entry=>entry.type==='bootloader'?'Original Dreambox U-Boot':`${names[entry.type] || 'Firmware'} · ${escape(entry.version)}`;
    const alreadyInstalled=pendingFirmware && isInstalled(pendingFirmware);
    const isRescue=pendingFirmware?.type==='rescue';
    const unavailableRescue=isRescue && (!rescueOffer?.internalAvailable || rescueOffer.entries[0]?.id!==pendingFirmware.id);
    const offer=rescueOffer?.entries[0];
    const bootBlocked=pendingFirmware?.type==='bootloader' && device.firmware.bootloaderSupported===false;
    main.innerHTML=`${back()}${intro('Maintenance · Device firmware','Keep your box ready.','Download and check firmware for this receiver, then confirm installation.')}<div class="card panel"><h2>${escape(device.modelLabel)}</h2><div class="row"><strong>Running Open Dream Rescue</strong><span>${escape(device.version)}</span></div><div class="row"><strong>Front processor</strong><span>${escape(device.firmware.frontprocessor)}</span></div><div class="row"><strong>Bootloader</strong><span>${escape(device.firmware.bootloader)}</span></div><div class="actions"><button class="secondary" data-action="refresh-firmware">Check for updates</button></div>${firmwareError?`<p class="warning">${escape(firmwareError)}</p>`:firmwareCatalog===null?'<p class="muted">Check the firmware catalogue to see available updates.</p>':''}</div><article class="card panel"><h2>Update Open Dream Rescue</h2><p>Update the rescue on internal storage. Your image slots and Recovery SD are kept.</p>${offer?`<div class="row"><strong>Online version</strong><span>${escape(offer.version)} · ${(offer.bytes/1048576).toFixed(1)} MiB</span></div><p>${!rescueOffer.internalAvailable?'Cannot identify a supported internal rescue partition.':rescueOffer.installed?'The online build is already installed.':'A different build is available for this receiver.'}</p>${rescueOffer.internalAvailable && !rescueOffer.installed?'<button data-action="download-rescue">Download and check ODR</button>':''}`:`<p class="muted" role="status">${escape(rescueError || 'Checking the ODR catalogue…')}</p>`}</article>${entries.map(entry=>`<article class="card panel"><h2>${firmwareName(entry)}</h2><p>${isInstalled(entry)?'This firmware is already installed. You can download it for checking.':'Download the firmware before reviewing the update.'}</p><p class="small muted">${(entry.bytes/1048576).toFixed(2)} MiB</p><button class="secondary" data-action="download-firmware" data-id="${escape(entry.id)}">Download and check</button></article>`).join('')}${pendingFirmware?`<article class="card panel"><h2>${alreadyInstalled?'Firmware checked':'Ready to install'}</h2><p>${firmwareName(pendingFirmware)} · ${escape(device.modelLabel)}</p><p>${alreadyInstalled?'This firmware is already installed. No update is needed.':bootBlocked?escape(device.firmware.bootloader):'The download, checksum and receiver compatibility checks passed.'}</p>${alreadyInstalled?'':'<p class="warning">Keep the power connected throughout the update. Have a recovery SD card ready before updating firmware.</p>'}<div class="actions"><button data-action="install-firmware"${bootBlocked?' disabled title="Internal U-Boot could not be verified"':unavailableRescue?' disabled title="Check the current ODR catalogue and internal storage"':alreadyInstalled?' disabled title="Already installed"':''}>${isRescue?'Install Open Dream Rescue':'Install firmware'}</button>${alreadyInstalled?'':'<button class="secondary" data-action="sd">Prepare recovery SD</button>'}</div></article>`:''}`;
    return;
  }
  main.innerHTML = `${back()}${intro('Maintenance · Device firmware','Support for older devices.','Check installed versions and select firmware for this model.')}<div class="card panel"><div class="row"><div><strong>Front processor</strong><small>${escape(device.firmware.frontprocessor)}</small></div><button class="secondary" data-action="firmware-plan" data-id="frontprocessor"${disabled(!demo)}>Preview update steps</button></div><div class="row"><div><strong>Bootloader</strong><small>${escape(device.firmware.bootloader)}</small></div><button class="secondary" data-action="firmware-plan" data-id="bootloader"${disabled(!demo)}>Preview update steps</button></div><p class="hint">Updates require an unambiguous model and version match. One and Two firmware files are preserved separately and without modification.</p><div id="plan-result" aria-live="polite"></div></div>`;
}
async function refreshFirmware() {
  firmwareError=null;
  const results=await Promise.allSettled([
    fetch('./cgi-bin/api.cgi?action=firmware-catalog',{cache:'no-store'}).then(async response=>{const result=await response.json();if(!response.ok || !Array.isArray(result.entries))throw Error(result.error || 'Firmware catalogue is unavailable.');return result.entries;}),
    fetch('./cgi-bin/api.cgi?action=firmware-ready',{cache:'no-store'}).then(async response=>response.ok?(await response.json()).firmware:null),
    fetch('./cgi-bin/api.cgi?action=rescue-catalog',{cache:'no-store'}).then(async response=>{const result=await response.json();if(!response.ok || result.entries?.length!==1 || result.entries[0].type!=='rescue')throw Error(result.error || 'ODR catalogue is unavailable.');return result;})
  ]);
  firmwareCatalog=results[0].status==='fulfilled'?results[0].value:[];
  firmwareError=results[0].status==='rejected'?results[0].reason.message:null;
  rescueOffer=results[2].status==='fulfilled'?results[2].value:null;
  rescueError=results[2].status==='rejected'?results[2].reason.message:null;
  pendingFirmware=results[1].status==='fulfilled'?results[1].value:null;
  if(location.hash==='#firmware')render();
}
function backupPage() {
  if (demo || !capable('backup')) return unavailable('Image and settings backups');
  main.innerHTML=`${back()}${intro('Maintenance · Backups','Keep a copy of your image.','Choose an installed image, create a backup and download it to your computer. The completed backup is also kept in the backup library when the internal data partition is available.')}<form id="backup-form" class="card panel"><label class="form-row">Image slot<select name="backup-target" required>${orderedSlots(device.slots).map(slot=>`<option value="${escape(slot.targetId || slot.id)}">Slot ${slot.number} · ${escape(slot.name)}</option>`).join('')}</select></label><div class="catalog"><label><input type="radio" name="backup-kind" value="image" checked><span><strong>Complete image</strong><small>Back up the selected image and its settings.</small></span></label><label><input type="radio" name="backup-kind" value="settings"><span><strong>Settings only</strong><small>Back up receiver, channel and network settings.</small></span></label></div><p class="hint">The backup is kept in the rescue system for download and in the backup library for a later restore. Creating another backup replaces the temporary download copy, but saved library entries stay until you delete them.</p><div class="actions"><button${disabled(!device.slots.length)}>Create backup</button><a class="button secondary" href="#library">Open backup library</a></div></form>`;
}
function sdPage() {
  if (!capable('sd')) return unavailable('Recovery SD card');
  const cards = device.hardware?.storage?.filter(item => item.type === 'SD') || [];
  const present = demo ? device.sd.present : cards.length > 0;
  main.innerHTML = `${back()}${intro('Maintenance · SD card','Your recovery path.','A dedicated rescue card that starts ODR. This is separate from an SD used to run normal images.')}<form id="sd-form" class="card panel"><h2>${present ? 'Select your SD card' : 'No SD card detected'}</h2>${!demo ? `<label class="form-row">SD card<select name="sd-target" required>${cards.map(card=>`<option value="${escape(card.id)}">${escape(card.name || card.id)} · ${bytes(card.bytes)} · /dev/${escape(card.id)}</option>`).join('')}</select></label><button type="button" class="secondary" data-action="refresh">Refresh devices</button>` : ''}<input type="hidden" name="sd-kind" value="recovery"><label class="check"><input name="download-odr" type="checkbox">Download ODR from the online catalogue</label><p class="small muted">Otherwise the installed ODR is used. An older, incompatible rescue is replaced by a checked download.</p><p>The card contains the model-specific boot files and ODR. Starting it does not automatically format or repair internal storage.</p><label class="check"><input name="erase-sd" type="checkbox" required>I confirm that the data on this SD card may be erased.</label><div class="actions"><button${disabled(!capable('sd') || !present)}>${demo ? 'Preview creation plan' : 'Create SD card'}</button></div><div id="plan-result" aria-live="polite"></div></form>`;
}
function systemSD() {
  const cards=(device.hardware?.storage || []).filter(x=>x.type==='SD');
  const slots=orderedSlots(device.slots).filter(x=>x.bootable);
  const counts=Array.from({length:8},(_,i)=>'<option>'+(i+1)+'</option>').join('');
  main.innerHTML=back()+intro('Maintenance · System SD','Run an image from SD','This card starts a normal image with its own kernel and root filesystem. Keep your dedicated Recovery SD separate.')+
    '<section class="card panel"><h2>1. Choose an image</h2><div class="actions"><button data-action="upload">Upload image</button><button data-action="download">Browse online images</button></div>'+
    (slots.length?'<form id="clone-form"><label class="form-row">Or copy an internal image<select name="slot">'+slots.map(s=>'<option value="'+escape(s.targetId || s.id)+'">'+escape(s.name)+'</option>').join('')+'</select></label><button class="secondary">Prepare a copy</button></form>':'')+
    '<p>'+ (image?'Checked image: <strong>'+escape(image.name)+'</strong>':'Load an image first to create a card or install in another SD slot.')+'</p></section>'+
    '<form id="system-form" class="card panel"><h2>2. Choose the card and operation</h2>'+
    (device.bootProfile==='sd-recovery'?'<p>ODR is running in RAM. Remove the Recovery SD, insert your separate System SD and refresh devices.</p>':'')+
    '<label class="form-row">SD card<select name="card" required>'+cards.map(c=>'<option value="'+escape(c.cid)+'">'+escape(c.name || c.id)+' · '+bytes(c.bytes)+'</option>').join('')+'</select></label>'+
    (cards.length?'':'<p>No SD card detected.</p>')+'<button type="button" data-action="refresh" class="secondary">Refresh devices</button>'+
    '<label class="form-row">Operation<select name="operation"><option value="create">Create a new System SD (erase the entire card)</option><option value="install">Replace one slot on an existing System SD</option><option value="select">Change the startup slot on an existing System SD</option></select></label>'+
    '<label class="form-row"><span id="system-number">Number of image slots</span><select name="number">'+counts+'</select></label><p class="muted" id="system-detail">Slot 1 receives the checked image. Each slot needs at least 1 GiB.</p>'+
    '<button'+disabled(!cards.length || demo || device.readOnly)+'>Review selection</button></form>';
}
function gptPage() {
  if (device.bootProfile !== 'sd-recovery') { location.hash = 'maintenance'; return; }
  main.innerHTML = `${back()}${intro('Recovery SD · Internal storage','GPT recovery','Check the partition table before deciding whether to repair or rebuild it.')}<section class="card panel"><h2>Internal eMMC</h2><p><strong>${escape(storageLabel(device))}</strong></p><button data-action="check-storage"${disabled(device.emmcStatus!=='available')}>Check partition table</button><p id="storage-result" role="status">This check reads storage metadata. It does not change your images.</p></section><section class="card panel"><h2>${device.layout==='legacy'?'Convert Legacy / MBR to GPT':device.layout==='gpt'?'Repair or rebuild GPT':'Repair or rebuild internal storage'}</h2>${capable('migration') && device.layout==='legacy' ? '<p>Keep the Recovery SD inserted. Conversion erases the internal image, settings and data. The internal rescue is kept.</p><label class="form-row">Image slots <select id="gpt-slots"><option>1</option><option>2</option><option>3</option><option selected>4</option><option>5</option></select></label><button data-action="convert-gpt">Convert to GPT</button>' : device.layout==='legacy' && device.migration?.firmwareBlocker ? `<p class="warning" role="alert">GPT conversion is blocked. ${escape(device.migration.firmwareBlocker)}</p><button class="secondary" data-action="firmware">Open Device firmware</button>` : '<p>Use the check above to inspect the existing partition table.</p>'}</section>`;
  if(!demo && device.layout==='gpt' && device.capabilities?.legacyRestore===true)
    main.insertAdjacentHTML('beforeend','<section class="card panel"><h2>Restore Legacy / MBR</h2><p>First check whether this receiver can return to the factory layout. This check only reads internal storage.</p><button class="secondary" data-action="legacy-check">Check Legacy restoration</button></section>');
}
function showPlan(plan) {
  document.querySelector('#plan-result').innerHTML = `<div class="result"><h3>Plan checked · no action performed</h3><p class="small">Interaction preview. This plan does not perform any device action.</p><ol>${plan.steps.map(step=>`<li>${escape(step)}</li>`).join('')}</ol></div>`;
  document.querySelector('#plan-result').scrollIntoView({block:'nearest',behavior:'smooth'});
}
async function confirm(title, text, accept) {
  const dialog = document.querySelector('#confirm-dialog');
  document.querySelector('#dialog-title').textContent = title;
  document.querySelector('#dialog-body').textContent = text;
  document.querySelector('#dialog-accept').textContent = accept;
  dialog.returnValue = '';
  dialog.showModal();
  return new Promise(resolve => dialog.addEventListener('close',()=>resolve(dialog.returnValue==='confirm'),{once:true}));
}
async function askText(title, text, value, accept = 'Save') {
  const dialog = document.querySelector('#text-dialog');
  const input = document.querySelector('#text-dialog-input');
  document.querySelector('#text-dialog-title').textContent = title;
  document.querySelector('#text-dialog-body').textContent = text;
  document.querySelector('#text-dialog-accept').textContent = accept;
  input.value = value || '';
  dialog.returnValue = '';
  dialog.showModal();
  input.focus();
  return new Promise(resolve => dialog.addEventListener('close',()=>resolve(dialog.returnValue==='accept'?input.value.trim():null),{once:true}));
}
async function startInstall(kind) {
  if(location.hash==='#system-sd')sessionStorage.setItem('odr-system-source','yes');
  else sessionStorage.removeItem('odr-system-source');
  image=null;selectedSlot=null;currentStep=1;source=kind;catalogue=null;catalogueError=null;location.hash='install';render();
  if(kind==='download' && !demo) {
    try {
      const response=await fetch('./cgi-bin/api.cgi?action=catalog',{cache:'no-store',signal:AbortSignal.timeout(40000)});
      const result=await response.json();
      if(!response.ok || !Array.isArray(result.entries))throw Error(result.error || 'The OTA catalogue is unavailable.');
      catalogue=result.entries;
    } catch(error) { catalogueError=error.message; }
    if(location.hash==='#install' && source==='download' && currentStep===1)install();
  }
}
function selectDestination(nextImage) { image=nextImage;selectedSlot=legacyTarget(device)?.id || null;currentStep=selectedSlot?3:2; }
function readyImage(nextImage) { selectDestination(nextImage);install(); }
function render() {
  if (!device) return;
  const route = location.hash.slice(1) || 'home';
  const section = ['home','install'].includes(route) ? '#home' : ['health','support','tv','bootmenu','library','history'].includes(route) ? '#health' : '#maintenance';
  document.querySelectorAll('nav a').forEach(link => link.setAttribute('aria-current',link.hash === section?'page':'false'));
  ({home,install,maintenance,firmware,network:networkPage,backup:backupPage,sd:sdPage,'system-sd':systemSD,gpt:gptPage,job:jobPage,health:healthPage,support:supportPage,tv:tvPage,bootmenu:bootMenuPage,library:libraryPage,history:historyPage}[route] || home)();
  const rail = route === 'home' ? main.querySelector('.workspace-rail') : null;
  if (['home','maintenance','network'].includes(route)) {
    if (route === 'home') {
      const status = main.querySelector('#rail-status');
      if (status) status.innerHTML = wifiCard();
      else main.insertAdjacentHTML('beforeend', wifiCard());
    } else main.insertAdjacentHTML('beforeend', wifiCard());
  }
  const attach = html => (rail || main).insertAdjacentHTML('beforeend', html);
  if(!demo && !device.readOnly && (route==='maintenance' || (route==='home' && device.bootProfile==='sd-recovery') || (route==='install' && image && currentStep>=2)))attach('<div class="card panel"><h2>System SD card</h2><p>Install a normal image on removable storage, independently of the internal image slots.</p><a class="button secondary" href="#system-sd">Use a System SD</a></div>');
  if(!demo && !device.readOnly && (route==='home' || route==='maintenance'))attach('<div class="card panel"><h2>Restart receiver</h2><p>Restart using the current boot selection. An inserted bootable SD card may take priority.</p><button class="secondary" data-action="normal-restart">Restart receiver</button></div>');
  if(!demo && !device.readOnly && route==='maintenance' && device.layout==='gpt')main.insertAdjacentHTML('beforeend','<div class="card panel"><h2>Repair boot menu</h2><p>Rebuild a missing or damaged bootconfig.txt from the internal image slots. Preview the entries before saving.</p><button class="secondary" data-action="menu-preview">Preview boot menu</button></div>');
  if (job && route !== 'job') main.insertAdjacentHTML('afterbegin', '<div class="hint row"><span>A recovery operation has a status to review.</span><a href="#job">View operation</a></div>');
}
main.addEventListener('click',async event=>{
  const hit=event.target.closest('[data-action], [data-copy]');
  if(!hit || hit.disabled)return;
  if(hit.dataset.copy !== undefined && hit.dataset.action === undefined){
    try{await copyText(hit.dataset.copy);notify('Copied to the clipboard.');}
    catch(error){notify(error.message);}
    return;
  }
  const button=hit;
  try {
    const action=button.dataset.action;
    if(action==='use-slot-copy'){
      await loadPreparedImage();location.hash='system-sd';render();return;
    }
    if(action==='menu-preview' || action==='menu-repair'){
      const card=(device.hardware?.storage || []).find(x=>x.type==='MMC' && x.id==='mmcblk0');
      if(!card?.cid || demo || device.readOnly || device.layout!=='gpt')throw Error('No supported internal GPT layout found.');
      if(action==='menu-repair' && !await confirm('Replace the boot menu?', 'Save the entries shown in the preview. Custom entries will be replaced. If bootconfig.txt exists, ODR keeps a copy on the data partition. Your images and settings are preserved.', 'Save repaired menu'))return;
      await startJob({action,target:card.id,cid:card.cid,confirmed:'yes'});return;
    }
    if(action==='normal-restart'){
      if(!demo && !device.readOnly && await confirm('Restart receiver?', 'ODR will close and the receiver will start using its current boot selection.', 'Restart receiver'))await startJob({action:'boot',target:'normal-restart',confirmed:'yes'});
      return;
    }
    if(action==='legacy-check' || action==='restore-legacy'){
      await loadDevice();
      const mmc=(device.hardware?.storage || []).filter(x=>x.type==='MMC');
      if(demo || device.bootProfile!=='sd-recovery' || device.layout!=='gpt' || device.capabilities?.legacyRestore!==true || mmc.length!==1 || mmc[0].id!=='mmcblk0' || !mmc[0].cid)throw Error('Legacy service mode is unavailable for this receiver.');
      const request={action,target:mmc[0].id,cid:mmc[0].cid,confirmed:'yes'};
      if(action==='restore-legacy'){
        if(!await confirm('Erase all internal images and restore Legacy?', 'This permanently erases every internal image, all settings and data. One empty Legacy image area will be created. The installed rescue and the Recovery SD are kept. Keep power connected until verification finishes.', 'Erase and restore Legacy'))return;
        request.erase='MBR';
      }
      await startJob(request);return;
    }
    if(action==='convert-gpt'){
      const mmc=(device.hardware?.storage || []).filter(x=>x.type==='MMC');
      const count=document.querySelector('#gpt-slots').value;
      if(!capable('migration') || device.bootProfile!=='sd-recovery' || device.layout!=='legacy' || mmc.length!==1 || mmc[0].id!=='mmcblk0' || !mmc[0].cid || !/^[1-5]$/.test(count))throw Error('The internal storage could not be identified.');
      if(await confirm('Erase internal images and data?',`Create ${count} empty image slots. All internal images, settings and data will be lost. The internal rescue and this SD card are kept.`,'Erase and convert'))await startJob({action:'migrate',target:mmc[0].id,cid:mmc[0].cid,slots:count,erase:'all',confirmed:'yes'});
      return;
    }
    if(action==='check-storage'){
      const output=document.querySelector('#storage-result');button.disabled=true;output.textContent='Checking the internal partition table…';
      try{
        const r=await fetch('./cgi-bin/api.cgi?action=storage-check',{cache:'no-store',signal:AbortSignal.timeout(15000)});
        const result=await r.json();if(!r.ok)throw Error(result.error || 'Storage check failed.');
        output.textContent=storageCheckText(result.result);
      }catch(error){output.textContent=error.message;}
      finally{button.disabled=false;}
      return;
    }
    if(action==='show-slots')document.querySelector('#installed').scrollIntoView({behavior:'smooth'});
    else if(action==='home'){location.hash='home';render();}
    else if(action==='upload'||action==='download')await startInstall(action);
    else if(action==='load-ready'){await loadPreparedImage();location.hash='install';render();}
    else if(['firmware','network','backup','sd','gpt'].includes(action)){if (!demo) await loadDevice(); location.hash=action; render();if(action==='firmware' && !demo)void refreshFirmware();}
    else if(action==='refresh-firmware'){await loadDevice();await refreshFirmware();}
    else if(action==='restart-rescue'){await startJob({action:'boot',target:'internal-rescue',confirmed:'yes'});}
    else if(action==='download-rescue'){if(!rescueOffer?.internalAvailable || rescueOffer.installed)throw Error('Check the ODR catalogue first.');await startJob({action:'rescue-download',target:rescueOffer.entries[0].id,confirmed:'yes'});}
    else if(action==='download-firmware') {
      const entry=firmwareCatalog?.find(item=>item.id===button.dataset.id);
      if(!entry)throw Error('Reload the firmware catalogue and select an update.');
      await startJob({action:'firmware-download',target:entry.id,confirmed:'yes'});
    }
    else if(action==='install-firmware') {
      if(!pendingFirmware)throw Error('Download and check the firmware first.');
      const internal=device.hardware.storage.filter(item=>item.type==='MMC');
      if(internal.length!==1)throw Error('The receiver storage cannot be identified.');
      if(pendingFirmware.type==='rescue'){
        if(!rescueOffer?.internalAvailable || rescueOffer.installed || rescueOffer.entries[0].id!==pendingFirmware.id)throw Error('Check for ODR updates again.');
        if(await confirm('Install Open Dream Rescue?',`Replace internal rescue on ${device.modelLabel} with the checked online build. Keep the power on until verification finishes. Your image slots and Recovery SD will stay unchanged.`,'Install ODR'))await startJob({action:'rescue-update',target:pendingFirmware.id,cid:internal[0].cid,confirmed:'yes'});
      } else if(await confirm('Install firmware?',`${pendingFirmware.type==='bootloader'?'Bootloader':'Front processor'} ${pendingFirmware.version} for ${device.modelLabel}. Keep the power connected and have a recovery SD card ready.`,'Install firmware'))await startJob({action:'firmware-update',target:pendingFirmware.id,cid:internal[0].cid,confirmed:'yes'});
    }
    else if(action==='wifi-ap' || action==='wifi-forget'){
      if(demo || device.readOnly)throw Error('Wi-Fi settings require the rescue system.');
      const forget=action==='wifi-forget';
      if(await confirm(forget?'Forget the home network?':'Use the ODR hotspot?',forget?'Remove the saved Wi-Fi network and restart the ODR hotspot? This page disconnects.':'Leave your home network and restart the ODR hotspot? This page disconnects. Reconnect to the ODR Wi-Fi shown on the TV.',forget?'Forget network':'Use hotspot'))
        await startJob({action:'wifi',target:forget?'forget':'ap',confirmed:'yes'});
    }
    else if(action==='library-use' || action==='library-delete'){
      const id=button.dataset.id||'';
      if(!/^[A-Za-z0-9]{6}$/.test(id))throw Error('Choose a saved image from the library.');
      if(action==='library-delete'){
        if(!await confirm('Delete this saved image?','Remove the checked image from the data partition? Installed slots are not changed.','Delete image'))return;
        await startJob({action:'library-delete',target:id,confirmed:'yes'});
      } else {
        await startJob({action:'library-use',target:id,confirmed:'yes'});
      }
    }
    else if(action==='backup-library-delete'){
      const id=button.dataset.id||'';
      if(!/^[0-9a-f]{32}$/.test(id))throw Error('Choose a saved backup.');
      if(!await confirm('Delete this saved backup?','Remove the backup from the data partition? Installed slots are not changed.','Delete backup'))return;
      await startJob({action:'backup-library-delete',target:id,confirmed:'yes'});
    }
    else if(action==='backup-restore'){
      const id=button.dataset.id||'';
      const kind=button.dataset.kind||'';
      if(!/^[0-9a-f]{32}$/.test(id) || !['image','settings'].includes(kind))throw Error('Choose a saved backup.');
      const select=document.querySelector(`select[data-backup-slot="${id}"]`);
      const slot=select?.value;
      const mmc=(device.hardware?.storage||[]).find(item=>item.type==='MMC'&&item.id==='mmcblk0');
      if(!slot || !mmc?.cid)throw Error('Choose a destination slot.');
      const label=select.options[select.selectedIndex]?.textContent || slot;
      if(!await confirm(kind==='image'?'Restore this full image?':'Restore these settings?',kind==='image'?`${label} will be reformatted and replaced by the backup. The other slots are unchanged. Keep the power connected.`:`${label} keeps its image; only the saved settings are overwritten. Keep the power connected.`,'Restore backup'))
        return;
      await startJob({action:'backup-restore',target:id,slot,'backup-kind':kind,cid:mmc.cid,confirmed:'yes'});
    }
    else if(action==='library-save'){
      if(!image?.id)throw Error('Check an image before saving it to the library.');
      await startJob({action:'library-save',target:image.id,confirmed:'yes'});
    }
    else if(action==='create-support'){
      if(demo || !capable('support'))throw Error('Support bundles require the rescue system.');
      const result=document.querySelector('#support-result');
      button.disabled=true;
      if(result)result.innerHTML='<p class="loading">Collecting logs and creating the archive…</p>';
      try{
        const response=await fetch('./cgi-bin/api.cgi?action=support',{cache:'no-store',signal:AbortSignal.timeout(45000)});
        const value=await response.json();
        if(!response.ok || !value.support?.id)throw Error(value.error || 'The support bundle could not be created.');
        const support=value.support;
        if(result)result.innerHTML=`<div class="result"><h3>Support bundle ready</h3><p class="small">${shortBytes(support.bytes)} · SHA-256 <code>${escape(support.sha256)}</code></p><div class="actions"><a class="download-button" href="./cgi-bin/api.cgi?action=support-file&amp;id=${encodeURIComponent(support.id)}" download>Download support bundle</a></div><p class="small muted">The archive is kept until the next bundle or a restart.</p></div>`;
        notify('Support bundle ready to download.');
      }catch(error){if(result)result.innerHTML=`<p class="warning">${escape(error.message)}</p>`;}
      finally{button.disabled=false;}
    }
    else if(action==='tv-refresh'){
      screenshotNonce=Date.now();
      const image=document.querySelector('#tv-shot');
      if(image)image.src=`./cgi-bin/api.cgi?action=screenshot&t=${screenshotNonce}`;
      notify('TV screen refreshed.');
    }
    else if(action==='remote'){
      if(demo || !capable('remote'))throw Error('The TV remote is not available.');
      const key=button.dataset.key;
      const response=await fetch('./cgi-bin/api.cgi',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded','X-ODR-Token':device.token},body:new URLSearchParams({action:'remote',target:key,confirmed:'yes'})});
      const result=await response.json();
      if(!response.ok || result.error)throw Error(result.error || 'The remote button was not accepted.');
      const status=document.querySelector('#remote-status');
      if(status)status.textContent=`Sent: ${key.toUpperCase()}.`;
    }
    else if(action==='shutdown'){
      if(demo || !capable('shutdown'))throw Error('Shutdown is available only from the Recovery SD.');
      if(await confirm('Shut down the receiver?','ODR will power off the receiver. Wait until it has stopped, then remove the Recovery SD card.','Shut down'))
        await startJob({action:'shutdown',target:'poweroff',confirmed:'yes'});
    }
    else if(action==='network-test'){
      await startJob({action:'network-test',target:button.dataset.target,confirmed:'yes'});
    }
    else if(action==='menu-default' || action==='menu-up' || action==='menu-down' || action==='menu-rename' || action==='menu-delete'){
      await editMenu(action.slice(5),Number(button.dataset.index));
      return;
    }
    else if(action==='menu-reload'){
      menuDraft=null;bootMenuPage();return;
    }
    else if(action==='refresh'){if (!demo) await loadDevice(); render();}
    else if(action==='boot'){
      const slot=requireSlot(device,button.dataset.id,'boot');
      if (demo) {
        if(await confirm(legacyTarget(device)?'Start the internal image?':`Start slot ${slot.number}?`,`${slot.name}: The box would restart. This preview only checks the selection.`,'Preview boot selection'))notify(`Slot ${slot.number} selected. Preview complete; no restart performed.`);
      } else if (await confirm(legacyTarget(device)?'Start the internal image?':`Start slot ${slot.number}?`, `${slot.name}: The box will restart into this image.`, 'Start image')) {
        await startJob({action:'boot',target:slot.id,confirmed:'yes'});
      }
    } else if(action==='select-slot'){selectedSlot=requireSlot(device,button.dataset.id,'flash').id;install();}
    else if(action==='review'){requireSlot(device,selectedSlot,'flash');currentStep=3;install();}
    else if(action==='slot-back'){currentStep=2;install();}
    else if(action==='image-back')startInstall(source);
    else if(action==='flash-plan') {
      const plan=flashPlan(device,image,selectedSlot,document.querySelector('#overwrite-check').checked);
      if(demo)showPlan(plan);
      else {
        const internal=device.hardware.storage.filter(item=>item.type==='MMC');
        if(internal.length!==1 || !internal[0].cid)throw Error('Cannot identify the internal storage unambiguously.');
        await startJob({action:'flash',target:plan.targetId,image:plan.imageId,cid:internal[0].cid,confirmed:'yes'});
      }
    }
    else if(action==='firmware-plan')showPlan({steps:[`${button.dataset.id==='bootloader'?'Bootloader':'Front processor'}: read the installed version`,`${device.modelLabel}: select matching original firmware and checksum`,'Check prerequisites and explicitly confirm the update','Write, read back and verify the result']});
    else if(action.startsWith('scenario-')){device=demoDevice(action==='scenario-legacy'?'legacy':'gpt');image=null;selectedSlot=null;currentStep=1;maintenance();notify('Sample device changed.');}
    else if(action==='toggle-sd'){device.sd.present=!device.sd.present;notify(device.sd.present?'Sample SD inserted.':'Sample SD removed.');}
  }catch(error){notify(error.message);}
});
main.addEventListener('change',async event=>{
  if(event.target.id==='image-file'){
    const file=event.target.files[0];if(!file)return;
    if(!file.size){notify('The selected file is empty.');return;}
    if(demo)readyImage(demoImage(file.name,device.model));
    else {
      try { await uploadImage(file); }
      catch(error) {notify(error.message);}
    }
  }
  if(event.target.name==='sd-choice'){
    document.querySelector('#skip-warning').hidden=event.target.value!=='skip';
    document.querySelector('[name="skip-ack"]').checked=false;
  }
});
main.addEventListener('change',event=>{
  if(event.target.name!=='operation' || event.target.form?.id!=='system-form')return;
  const create=event.target.value==='create';
  document.querySelector('#system-number').textContent=create?'Number of image slots':'SD slot number';
  document.querySelector('#system-detail').textContent=create?'Slot 1 receives the checked image. Each slot needs at least 1 GiB.':event.target.value==='install'?'Only this SD slot will be replaced.':'Choose a slot with an image already installed.';
});
main.addEventListener('submit',async event=>{
  event.preventDefault();
  try{
    const form=event.target,data=new FormData(form);
    if(form.id==='system-form'){
      const op=data.get('operation'),n=data.get('number'),cid=data.get('card');
      if(!['create','install','select'].includes(op) || !/^[1-8]$/.test(n) || (op!=='select' && !image?.id))throw Error('Load and check an image first.');
      await loadDevice();const card=(device.hardware?.storage || []).find(x=>x.type==='SD' && x.cid===cid);
      if(!card || demo || device.readOnly)throw Error('The selected SD card is no longer available.');
      const what=op==='create'?'Erase the entire card, create '+n+' slot(s) and install the image in slot 1.':op==='install'?'Erase SD slot '+n+', install the image and make it the startup slot.':'Make SD slot '+n+' the startup slot.';
      if(await confirm('Confirm System SD operation',what+' Target: '+(card.name || card.id)+' ('+bytes(card.bytes)+'). Internal storage will stay unchanged.',op==='select'?'Set startup slot':'Erase and install'))
        await startJob({action:'system-'+op,target:card.id,cid,number:n,image:image?.id || '',erase:'yes',confirmed:'yes'});
    }else if(form.id==='clone-form'){
      await startJob({action:'slot-image',target:data.get('slot'),confirmed:'yes'});
    }else if(form.id==='catalog-form'){
      const entry=(demo ? demoCatalog.filter(item=>item.models.includes(device.model)) : catalogue || []).find(item=>item.id===data.get('catalog'));
      if(!entry)throw new Error('Please choose a compatible image.');
      if(demo)readyImage(demoImage(`${entry.name} · ${entry.version}`,device.model,entry.profile));
      else await startJob({action:'download',target:entry.id,confirmed:'yes'});
    }else if(form.id==='wifi-form') {
      if(demo || device.readOnly)throw Error('Wi-Fi settings require the rescue system.');
      const value=wifiCredentials(data.get('ssid')||'',data.get('psk')||'');
      if(await confirm('Connect to home Wi-Fi?',`ODR will leave the hotspot and join "${value.ssid}". This page disconnects; the new address appears on the TV. Telnet and FTP will be off.`,'Connect'))
        await startJob({action:'wifi',target:'connect',ssid:value.ssid,psk:value.password,confirmed:'yes'});
    }else if(form.id==='network-form') {
      if(demo || device.readOnly)throw Error('Ethernet settings require the rescue system.');
      await startJob({action:'network',target:data.get('link-mode'),confirmed:'yes'});
    }else if(form.id==='backup-form') {
      if(demo || !capable('backup'))throw Error('Backups are unavailable.');
      const slot=device.slots.find(item=>(item.targetId || item.id)===data.get('backup-target'));
      if(!slot)throw Error('Select an installed image to back up.');
      await startJob({action:'backup',target:slot.targetId || slot.id,kind:data.get('backup-kind'),confirmed:'yes'});
    }else if(form.id==='menu-form'){
      if(demo || device.readOnly || !capable('menuEdit'))throw Error('The boot menu editor requires the internal rescue.');
      const text=String(data.get('text')||'');
      if(!text.trim())throw Error('The boot menu cannot be empty.');
      const mmc=(device.hardware?.storage||[]).find(item=>item.type==='MMC'&&item.id==='mmcblk0');
      if(!mmc?.cid)throw Error('Cannot identify the internal eMMC.');
      if(await confirm('Save the boot menu?','The new menu is validated and written to the data partition. ODR keeps the previous menu beside it. Installed images are not changed.','Save boot menu')){
        menuDraft=null;
        await startJob({action:'menu-save',target:'mmcblk0',cid:mmc.cid,text,confirmed:'yes'});
      }
    }else if(form.id==='sd-form'){
      if (!data.has('erase-sd')) throw new Error('Confirm erasing the SD card first.');
      if (!demo) {
        const card = device.hardware.storage.find(item => item.type === 'SD' && item.id === data.get('sd-target'));
        if (!card) throw new Error('The selected SD card is no longer available. Refresh devices.');
        if (await confirm('Erase this SD card?', `${card.name || card.id} · ${bytes(card.bytes)} · /dev/${card.id}: All data on this card will be lost.`, 'Erase and create SD')) {
          await startJob({action:'sd',target:card.id,cid:card.cid,kind:data.has('download-odr')?'recovery-online':'recovery',confirmed:'yes'});
        }
        return;
      }
      if (!device.sd.present) throw new Error('No SD card detected.');
      showPlan({steps:[`${device.sd.label}: check card identity and capacity`,`Recovery SD for ${device.modelLabel}`,'Write the model-specific boot blob, partition layout and boot files','Read back the contents and safely unmount the card']});
    }
  }catch(error){notify(error.message);}
});

function factoryIdentity() {
  const identity=device.hardware?.identity;
  const fields=[['Printed serial number','printedSerial'],['Serial number','serial'],['Production date','productionDate'],['Model ID','mid']];
  return `<div class="row"><strong>Product</strong><span>${escape(device.modelLabel)}</span></div>${fields.map(([name,key])=>`<div class="row"><strong>${name}</strong><span>${identity?.available && identity[key]?escape(identity[key]):'Not available'}</span></div>`).join('')}${identity?.available?'':'<p class="small muted">Factory information could not be read in this rescue session.</p>'}`;
}
function hardware() {
  const hw = device.hardware;
  if (!hw) return '';
  return `<details class="card panel"><summary>Device information</summary>${factoryIdentity()}<div class="row"><strong>RAM</strong><span>${bytes(hw.memory.totalBytes)} total · ${bytes(hw.memory.availableBytes)} available</span></div>${hw.storage.map(item=>`<div class="row"><strong>${item.type === 'MMC' ? 'eMMC' : 'SD card'}</strong><span>${escape(item.name || item.id)} · ${bytes(item.bytes)}</span></div>`).join('')}${hw.network.map(item=>`<div class="row"><strong>${item.wireless ? 'WLAN' : 'LAN'} · ${escape(item.name)}</strong><span>${escape(item.state)}${item.name==='eth0' && device.ethernet?.speed?` · ${device.ethernet.speed} Mbit/s`:""}<br>MAC: ${escape(item.mac)}<br>${item.addresses.map(escape).join('<br>') || 'No IP address'}</span></div>`).join('')}${hw.network.some(item=>item.wireless) ? '' : '<p class="small muted">WLAN interface is not available.</p>'}<div class="row"><strong>Front processor</strong><span>${escape(device.firmware.frontprocessor)}</span></div><button class="secondary" data-action="refresh">Refresh devices</button></details>`;
}
async function loadDevice() {
  const response = await fetch('./cgi-bin/overview.cgi', {cache:'no-store'});
  if (!response.ok) throw new Error('Device information is unavailable. Check the connection and reload this page.');
  const next = await response.json();
  if (!['live-test','rescue'].includes(next.mode) || !Array.isArray(next.slots)) throw new Error('The device response has an unknown format.');
  device = next;
  document.querySelector('#device-model').textContent = device.modelLabel;
}
async function startJob(values) {
  if (['uploading','running','rebooting'].includes(job?.state)) { location.hash = 'job'; render(); return; }
  const response = await fetch('./cgi-bin/api.cgi', {method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded','X-ODR-Token':device.token},body:new URLSearchParams(values)});
  const result = await response.json();
  if (!response.ok || result.error) throw new Error(result.error || 'Cannot start the operation.');
  job = {...result, target:values.target, log:''};
  location.hash = 'job'; render();
  void pollJob();
}
async function loadPreparedImage() {
  const response=await fetch('./cgi-bin/api.cgi?action=image',{cache:'no-store'});
  const result=await response.json();
  if(!response.ok || result.image?.state!=='ready' || !result.image.models?.includes(device.model))throw Error('No checked image is available for this receiver.');
  selectDestination(result.image);
}
async function uploadImage(file) {
  const previous=await jobStatus();
  if(['uploading','running','rebooting'].includes(previous.state)) {
    job=previous;location.hash='job';render();void pollJob();
    notify('A recovery operation is already running. Wait until it finishes before uploading.');return;
  }
  await loadDevice();
  const limit=Number.isSafeInteger(device.uploadLimit) && device.uploadLimit>=0 ? Math.min(device.uploadLimit,768*1024*1024) : 768*1024*1024;
  if(file.size>limit)throw Error(`The image exceeds the available RAM upload limit (${bytes(limit)}).`);
  job={state:'uploading',id:null,action:'prepare',log:'Transferring the image to the Dreambox. Keep this page open until the upload finishes.'};
  location.hash='job';render();
  let rejection,uploadPending=true;
  // The receiver reports bytes actually received, including after navigation.
  // Monitor while the POST is open; a fetch response arrives only at the end.
  void (async()=>{
    while(uploadPending) {
      await new Promise(resolve=>setTimeout(resolve,500));
      if(!uploadPending)break;
      try {
        const next=await jobStatus();
        if(uploadPending && next.id && next.id!==previous.id && next.action==='prepare') {
          job=next;if(location.hash==='#job')jobPage();
        }
      } catch(error) { /* The POST response and recovery check decide the outcome. */ }
    }
  })();
  try {
    const response=await fetch('./cgi-bin/api.cgi?action=upload',{method:'POST',headers:{'Content-Type':'application/octet-stream','X-ODR-Token':device.token},body:file});
    const result=await response.json();
    uploadPending=false;
    if(!response.ok || result.error) {rejection=result.error || `Image upload failed (HTTP ${response.status}).`;throw Error(rejection);}
    job={...result,log:'Upload complete. Checking the image...'};
    if(location.hash==='#job')jobPage();
    void pollJob();
  } catch(error) {
    uploadPending=false;
    // A lost HTTP reply does not tell us whether the receiver accepted the file.
    // Recover its actual job instead of reporting a failed operation blindly.
    try {
      const current=await jobStatus();
      if(current.id && current.id!==previous.id) {
        job=current;
        if(current.state==='complete' && current.action==='prepare') {
          await loadPreparedImage();location.hash='install';render();return;
        }
        location.hash='job';render();void pollJob();return;
      }
    } catch(statusError) { /* Keep an uncertain result until the user reconnects. */ }
    job={...job,state:rejection?'failed':'disconnected',log:rejection || 'The upload connection was interrupted. Reconnect to check whether the receiver accepted the image before trying again.'};
    location.hash='job';render();
  }
}
function jobPage() {
  if (!job) return unavailable('No recovery operation');
  if(job.action==='slot-image' && ['failed','complete'].includes(job.state)){
    const done=job.state==='complete';
    main.innerHTML=back()+'<div class="card panel"><h1>'+(done?'Image copy ready':'Could not prepare the slot image')+'</h1><p>'+(done?'Choose the SD card and review the installation.':'The source slot was opened read-only. No SD card was written.')+'</p><div class="actions">'+(done?'<button data-action="use-slot-copy">Continue to System SD</button>':'<a class="button" href="#system-sd">Back to System SD</a>')+'</div><details'+(done?'':' open')+'><summary>Details</summary><pre>'+escape(terminalText(job.log))+'</pre></details></div>';return;
  }
  if(job.action==='shutdown' && ['running','complete','rebooting','disconnected'].includes(job.state)){
    main.innerHTML='<div class="card panel"><h1>Shutting down</h1><p>Wait until the receiver has powered off, then remove the Recovery SD card. Keep the power connected until the front LED is off.</p></div>';return;
  }
  if(job.state==='complete' && job.action==='backup-library-delete'){
    main.innerHTML=back()+'<div class="card panel"><h1>Saved backup deleted</h1><p>The backup library entry was removed. Installed slots were not changed.</p><div class="actions"><a class="button" href="#library">Back to library</a><button class="secondary" data-action="home">Back to overview</button></div></div>';return;
  }
  if(job.state==='complete' && job.action==='backup-restore'){
    main.innerHTML=back()+'<div class="card panel"><h1>Backup restored</h1><p>The destination slot was restored and its kernel was verified. Review the installed images before restarting.</p><div class="actions"><a class="button" href="#home">Back to overview</a><button class="secondary" data-action="normal-restart">Restart receiver</button></div><details><summary>Details</summary><pre>'+escape(terminalText(job.log))+'</pre></details></div>';return;
  }
  if(job.state==='complete' && job.action==='library-save'){
    main.innerHTML=back()+'<div class="card panel"><h1>Image saved to the library</h1><p>The checked image is on the data partition and can be installed later without another download.</p><div class="actions"><a class="button" href="#library">Open image library</a><button class="secondary" data-action="load-ready">Continue installation</button><button class="secondary" data-action="home">Back to overview</button></div></div>';return;
  }
  if(job.state==='complete' && job.action==='library-delete'){
    main.innerHTML=back()+'<div class="card panel"><h1>Saved image deleted</h1><p>The library entry was removed. Installed slots were not changed.</p><div class="actions"><a class="button" href="#library">Back to image library</a><button class="secondary" data-action="home">Back to overview</button></div></div>';return;
  }
  if(job.state==='complete' && job.action==='library-use'){
    main.innerHTML=back()+'<div class="card panel"><h1>Saved image ready</h1><p>The checked image was verified and copied into rescue RAM. Choose its destination slot next.</p><div class="actions"><button data-action="load-ready">Choose destination slot</button><a class="button secondary" href="#library">Back to image library</a></div></div>';return;
  }
  if(job.state==='complete' && job.action==='menu-save'){
    main.innerHTML=back()+'<div class="card panel"><h1>Boot menu saved</h1><p>The new menu was validated, written and verified. The previous menu is kept on the data partition.</p><div class="actions"><a class="button" href="#bootmenu">Back to boot menu</a><button class="secondary" data-action="home">Back to overview</button></div><details><summary>Details</summary><pre>'+escape(terminalText(job.log))+'</pre></details></div>';return;
  }
  if(job.action==='network-test' && ['complete','failed'].includes(job.state)){
    const passed=job.state==='complete';
    main.innerHTML=back()+'<div class="card panel"><h1>'+(passed?'Network test passed':'Network test failed')+'</h1><p>'+(passed?'The tested path answered from the receiver.':'The receiver could not reach the tested path. Review the log and the current Wi-Fi mode.')+'</p><pre>'+escape(terminalText(job.log))+'</pre><div class="actions"><button data-action="network-test" data-target="'+(job.target==='internet'?'internet':'gateway')+'">Test again</button><a class="button secondary" href="#health">Back to system</a></div></div>';return;
  }
  if(job.state==='complete' && ['menu-preview','menu-repair'].includes(job.action)){
    const preview=job.action==='menu-preview';
    main.innerHTML=back()+'<div class="card panel"><h1>'+(preview?'Review the proposed boot menu':'Boot menu repaired')+'</h1><p>'+(preview?'Nothing has been changed. The first bootable image will be the default, or Recovery if there is no bootable image.':'The menu has been saved and verified. Your installed images are unchanged.')+'</p><pre>'+escape(terminalText(job.log))+'</pre><div class="actions">'+(preview?'<button data-action="menu-repair">Save repaired menu</button>':'')+'<a class="button secondary" href="#maintenance">Back to maintenance</a></div></div>';return;
  }
  if(job.state==='complete' && job.action.startsWith('system-')){
    main.innerHTML=back()+'<div class="card panel"><h1>Your System SD is ready</h1><p>Shut down the receiver. Leave this System SD inserted and switch the receiver on to start its selected image. Keep your Recovery SD in a safe place.</p><div class="actions"><a class="button" href="#home">Back to overview</a><a class="button secondary" href="#system-sd">Manage SD slots</a></div><details><summary>Details</summary><pre>'+escape(terminalText(job.log))+'</pre></details></div>';return;
  }
  if(job.action==='boot' && job.target==='normal-restart' && ['running','rebooting','boot-offline','boot-unconfirmed'].includes(job.state)){
    main.innerHTML='<div class="card panel"><h1>Receiver restart requested</h1><p>Watch the TV for the next boot. Open the displayed address if the receiver returns to rescue.</p></div>';return;
  }
  if(job.action==='boot' && job.target==='internal-rescue' && ['running','rebooting','boot-offline','boot-unconfirmed'].includes(job.state)){
    main.innerHTML=`<div class="card panel"><h1>${job.state==='running'?'Preparing internal rescue':'Internal rescue restart requested'}</h1><p>Watch the TV for the rescue address. Open it in your browser to install an image.</p></div>`;return;
  }
  if(job.action==='boot' && ['running','rebooting','boot-offline','boot-unconfirmed'].includes(job.state)){
    const message=job.state==='running' ? 'Preparing the selected boot target. ODR will close when the receiver restarts.' : job.state==='boot-unconfirmed' ? 'The start request was accepted, but ODR went offline before it reported the restart. Check the TV to see which image started.' : 'ODR is handing control to the selected image. The rescue web interface closes during restart. Watch the TV for the image to start.';
    main.innerHTML=`<div class="card panel"><h1>${job.state==='running'?'Preparing to start the image':job.state==='boot-unconfirmed'?'Start requested':'Restarting the receiver'}</h1><p>${message}</p>${job.state==='boot-unconfirmed'?'<a href="./">Check whether rescue is still online</a>':''}</div>`;return;
  }
  if(job.action==='legacy-check' && job.state==='complete'){
    main.innerHTML=`${back()}<div class="card panel"><h1>Legacy restoration check passed</h1><p>No internal data has been changed. Continuing will erase all installed images and settings.</p><div class="actions"><button data-action="restore-legacy">Restore Legacy / MBR</button><a href="#gpt">Back to GPT recovery</a></div></div>`;return;
  }
  if(job.action==='restore-legacy' && job.state==='complete'){
    main.innerHTML=`${back()}<div class="card panel"><h1>Legacy / MBR restored</h1><p>The single image area is empty. Your internal rescue has been verified.</p><p>Remove the Recovery SD, then restart into internal rescue to install an image. To test the conversion back to GPT, leave the card inserted and restart into Recovery SD instead.</p><div class="actions"><button data-action="restart-rescue">Restart into internal rescue</button><a href="#home">Back to overview</a></div></div>`;return;
  }
  if(job.action==='migrate' && job.state==='complete'){
    main.innerHTML=`${back()}<div class="card panel"><h1>GPT conversion complete</h1><p>Remove the Recovery SD, then restart into internal rescue to install an image.</p><div class="actions"><button data-action="restart-rescue">Restart into internal rescue</button><a href="#gpt">View internal storage</a></div></div>`;return;
  }
  if(job.state==='complete' && ['rescue-download','rescue-update'].includes(job.action)){
    const done=job.action==='rescue-update';main.innerHTML=`${back()}<div class="card panel"><h1>${done?'Internal rescue updated':'ODR download checked'}</h1><p>${done?'The installed build was verified. It will run the next time you start internal rescue.':'The checksum, boot profile and receiver model match. Review the update before installation.'}</p><button data-action="firmware">${done?'Back to device firmware':'Review ODR update'}</button></div>`;return;
  }
  const titles = {uploading:'Uploading image…',running:'Working…',complete:'Completed',rebooting:'Restarting…',failed:'Operation failed',disconnected:'Connection lost'};
  const installed=job.state==='complete' && job.action==='flash';
  const sdCreated=job.state==='complete' && job.action==='sd';
  const firmwareDownloaded=job.state==='complete' && job.action==='firmware-download';
  const firmwareUpdated=job.state==='complete' && job.action==='firmware-update';
  const backupCreated=job.state==='complete' && job.action==='backup';
  const networkApplied=job.state==='complete' && job.action==='network';
  const wifiApplied=job.state==='complete' && job.action==='wifi';
  const wifiSuccess=wifiApplied?'<p>The Wi-Fi change has been applied. If the receiver joined your home network, this page is no longer reachable; use the address shown on the TV.</p><div class="actions completion-actions"><button class="secondary" data-action="home">Back to overview</button></div>':'';
  // Joining a home network ends this connection; the browser cannot learn the
  // new address by itself, so point at the TV instead of offering a retry here.
  const wifiMoved=job.state==='disconnected' && job.action==='wifi' && job.target==='connect'?'<p>ODR is switching to your home network, so this address is no longer valid. Open the address shown on the TV from a device in that network. Telnet and FTP are off in this mode. If the connection failed, the hotspot returns and this page works again.</p>':'';
  const networkSuccess=networkApplied?'<p>Your Ethernet settings have been applied for this rescue session.</p><div class="actions completion-actions"><button data-action="network">View network settings</button><button class="secondary" data-action="home">Back to overview</button></div>':'';
  const slot=installed ? device.slots.find(slot=>slot.id===job.target || slot.targetId===job.target) : null;
  const success=installed ? `<p>${legacyTarget(device)?'Your new internal image is ready.':slot?`Your new image is ready in slot ${slot.number}.`:'Your image is ready.'} Start it now, or return to the overview to install another image.</p><div class="actions completion-actions">${slot?`<button data-action="boot" data-id="${escape(slot.id)}"${disabled(!capable('boot') || !slot.bootable)}>Start new image</button>`:''}<button class="secondary" data-action="home">Back to overview</button></div>`:'';
  const sdSuccess=sdCreated ? `<p>Your recovery SD card for ${escape(device.modelLabel)} has been written and verified.</p><p><strong>Remove the card, label it “${escape(device.modelLabel)} Recovery” and keep it for emergencies.</strong> Use it only with this model. To check it now, shut down the receiver and start it with this card inserted. ODR must show “Recovery SD” before you begin internal storage maintenance.</p><div class="actions completion-actions"><button data-action="home">Back to overview</button><button class="secondary" data-action="sd">Prepare another SD card</button></div>`:'';
  const firmwareSuccess=firmwareDownloaded?'<p>The firmware has been downloaded and checked. Review the result to see whether installation is needed.</p><div class="actions completion-actions"><button data-action="firmware">Review firmware</button><button class="secondary" data-action="home">Back to overview</button></div>':firmwareUpdated?'<p>The firmware operation completed successfully. You can return to the overview or check the installed firmware.</p><div class="actions completion-actions"><button data-action="home">Back to overview</button><button class="secondary" data-action="firmware">View firmware</button></div>':'';
  const backupSuccess=backupCreated?`<p>Your backup is ready. When the internal data partition is available, a copy is also kept in the backup library.</p><p><strong>Download the backup to your computer now as an extra copy.</strong></p><div class="actions completion-actions"><a class="download-button" href="./cgi-bin/api.cgi?action=backup-file&amp;id=${encodeURIComponent(job.id)}" download>Download backup</a><a class="button secondary" href="#library">Open library</a><button class="secondary" data-action="home">Back to overview</button></div>`:'';
  const detailsOpen=job.state==='failed' || main.querySelector('.job-details')?.open;
  const progress=progressView(job),active=['uploading','running'].includes(job.state);
  const meter=active?`<div class="job-progress"><div class="progress-heading"><strong>${escape(progress.label)}</strong><span id="progress-percent">${progress.percent===null?'':`${progress.percent.toFixed(1)}%`}</span></div><progress id="job-progress" max="100"${progress.percent===null?'':` value="${progress.percent}"`} aria-label="${escape(progress.label)}"></progress><div id="transfer-details" class="progress-heading small muted"><span>${escape(progress.amount)}</span><span>${escape(progress.speed)}</span></div></div>`:'';
  main.innerHTML = `${back()}<div class="card panel"><h1 id="job-title">${installed?'Image installed successfully':sdCreated?'SD card created successfully':firmwareDownloaded?'Firmware downloaded successfully':firmwareUpdated?'Firmware update completed':backupCreated?'Backup created successfully':networkApplied?'Ethernet settings applied':wifiApplied?'Wi-Fi settings applied':titles[job.state] || 'Operation status'}</h1>${installed?success:sdCreated?sdSuccess:firmwareSuccess || backupSuccess || networkSuccess || wifiSuccess || wifiMoved || (job.state === 'disconnected' ? '<p>The result could not be confirmed. Reconnect to check the operation.</p><a href="./#job">Reconnect</a>' : `<p class="small muted">${job.state === 'uploading' ? 'Keep this browser tab open until the transfer finishes.' : 'You can leave this page and return to view the operation.'}</p>`)}${meter}<details class="job-details"${detailsOpen?' open':''}><summary>Details</summary><pre id="job-log">${escape(terminalText(job.log))}</pre></details>${job.state === 'complete' && ['prepare','download'].includes(job.action) ? '<button data-action="load-ready">Choose destination slot</button>' : ''}</div>`;
}
async function jobStatus() {
  const reply = await fetch('./cgi-bin/api.cgi?action=status', {cache:'no-store',signal:AbortSignal.timeout(10000)});
  if (!reply.ok) throw new Error('Cannot read operation status');
  const result = await reply.json();
  if (!['idle','uploading','running','complete','failed','rebooting'].includes(result.state) || typeof result.id !== 'string' || typeof result.log !== 'string') throw new Error('Invalid operation status');
  return result;
}
async function pollJob() {
  const id = job?.id;
  if (!id || pollingJob === id) return;
  pollingJob = id;
  try {
    while (job?.id === id && ['uploading','running','rebooting'].includes(job.state)) {
      await new Promise(resolve=>setTimeout(resolve,1000));
      let next;
      try {next=await jobStatus();}
      catch(error) {
        if(job.action!=='network' && job.action!=='wifi')throw error;
        // Renegotiation or a Wi-Fi mode switch can interrupt HTTP. Joining a
        // home network never returns to this address, so stop waiting early.
        const waitAttempts = job.action==='wifi' ? (job.target==='connect'?3:12) : 12;
        for(let attempt=0;attempt<waitAttempts && !next;attempt++) {
          await new Promise(resolve=>setTimeout(resolve,2000));
          try {next=await jobStatus();} catch(retryError) { /* Keep waiting for the link. */ }
        }
        if(!next)throw error;
      }
      if (job?.id !== id) return;
      if (next.id !== id) throw new Error('Operation identity changed');
      job = {...next,target:next.target || job.target};
      if (job.state==='complete' && ['prepare','download','slot-image','library-use'].includes(job.action)) {
        await loadPreparedImage();
        if(location.hash==='#job') {location.hash=job.action==='slot-image' || sessionStorage.getItem('odr-system-source')==='yes'?'system-sd':'install';sessionStorage.removeItem('odr-system-source');render();}
      }
      if(job.state==='complete' && ['flash','network','firmware-update','migrate','restore-legacy','menu-save'].includes(job.action))await loadDevice().catch(()=>notify('Operation completed. Reload to refresh storage information.'));
      if (location.hash === '#job') jobPage();
    }
  } catch (error) {
    if (job?.id === id) {
      job = {...job,state:job.action==='boot'?(job.state==='rebooting'?'boot-offline':'boot-unconfirmed'):'disconnected'};
      if (location.hash === '#job') jobPage();
      else notify(job.action==='boot'?'Start requested. Check the TV for the installed image.':'Connection lost. Open the operation status to reconnect.');
    }
  } finally { if (pollingJob === id) pollingJob = null; }
}
window.addEventListener('hashchange',render);
if ('serviceWorker' in navigator && location.protocol?.startsWith('http')) navigator.serviceWorker.register('./sw.js').catch(() => {});
try {
  if(demo)device=demoDevice();
  else {
    await loadDevice();
    if (device.mode === 'rescue') {
      try { const previous = await jobStatus(); if (previous.id && (['uploading','running','rebooting'].includes(previous.state) || ['prepare','download'].includes(previous.action) || location.hash === '#job')) job = previous; }
      catch (error) { if (location.hash === '#job') throw error; }
      if(location.hash==='#install' || location.hash==='#system-sd') {try {await loadPreparedImage();} catch(error) {currentStep=1;}}
    }
  }
  const banner=document.querySelector('#mode-banner');banner.hidden=!demo;
  banner.textContent=demo?'Interaction preview · sample data · no downloads, flashing or restarts':'';
  document.querySelector('#connection').textContent=demo?'Preview':device.modelLabel;
  document.querySelector('#device-model').textContent=device.modelLabel;
  render();
  if(location.hash==='#firmware' && !demo)void refreshFirmware();
  if (['uploading','running','rebooting'].includes(job?.state)) void pollJob();
}catch(error){main.innerHTML=`<div class="card panel"><h1>Connection unavailable</h1><p>${escape(error.message)}</p><a href="./">Reconnect</a></div>`;document.querySelector('#connection').textContent='Not connected';}
