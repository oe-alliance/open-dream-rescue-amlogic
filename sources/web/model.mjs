export function orderedSlots(slots) {
  const identities = new Set();
  return [...slots].sort((a, b) => a.number - b.number).filter(slot => {
    if (!slot.id || !slot.targetId || !Number.isSafeInteger(slot.number) || identities.has(slot.targetId)) return false;
    identities.add(slot.targetId);
    return true;
  });
}

export function recoveryWifi(wifi) {
  if (!wifi) return null;
  const states = ['starting', 'ready', 'unavailable', 'failed'];
  const state = states.includes(wifi.state) ? wifi.state : 'failed';
  const mode = ['ap', 'sta', 'setup', 'off'].includes(wifi.mode) ? wifi.mode : 'off';
  const result = {state, mode, ready:false, ssid:'', password:'', address:'', message:typeof wifi.message === 'string' ? wifi.message : ''};
  if (state !== 'ready') return result;
  const octets = typeof wifi.address === 'string' && /^\d{1,3}(?:\.\d{1,3}){3}$/.test(wifi.address) ? wifi.address.split('.').map(Number) : [];
  const password = typeof wifi.password === 'string' ? wifi.password : '';
  if (typeof wifi.ssid !== 'string' || !/^[\x20-\x7e]{1,32}$/.test(wifi.ssid) ||
      (mode === 'ap' && !/^[\x20-\x7e]{8,63}$/.test(password)) ||
      (mode === 'sta' && password !== '') ||
      mode === 'setup' ||
      octets.length !== 4 || octets.some(value => value > 255) || octets[0] === 0 || octets[0] === 127 || octets[0] >= 224) {
    result.state = 'failed';
    result.message = 'Recovery Wi-Fi status could not be read.';
    return result;
  }
  return {...result, ready:true, ssid:wifi.ssid, password:mode === 'ap' ? password : '', address:wifi.address};
}

export function wifiCredentials(ssid, password) {
  if (typeof ssid !== 'string' || !/^[\x20-\x7e]{1,32}$/.test(ssid)) throw new Error('Enter the Wi-Fi network name (1-32 characters).');
  if (typeof password !== 'string' || !/^[\x20-\x7e]{8,63}$/.test(password)) throw new Error('Enter the Wi-Fi password (8-63 characters).');
  return {ssid, password};
}

export function requireSlot(device, id, operation) {
  const slot = orderedSlots(device.slots).find(item => item.id === id);
  if (!slot) throw new Error('The selected slot is no longer available. Please select it again.');
  if (operation === 'boot' && !slot.bootable) throw new Error('No bootable image was detected in this slot.');
  if (operation === 'flash' && (slot.readOnly || (device.mode === 'live-test' && slot.active))) throw new Error('The running or write-protected slot cannot be overwritten.');
  return slot;
}

export function legacyTarget(device) {
  if(device.bootProfile!=='internal' || device.layout!=='legacy' || !device.capabilities?.flash)return null;
  const targets=orderedSlots(device.slots);
  if(targets.length!==1)return null;
  const target=targets[0];
  return target.id==='dreambox-rootfs' && target.targetId===target.id && !target.readOnly && !target.active ? target : null;
}

export function flashPlan(device, image, slotId, acknowledged) {
  if (!image || image.state !== 'ready') throw new Error('Load the complete image first.');
  if (!image.models.includes(device.model)) throw new Error('This image is not compatible with the detected Dreambox.');
  const slot = requireSlot(device, slotId, 'flash');
  if (!acknowledged) throw new Error('Please confirm overwriting the selected slot.');
  return {type:'flash', imageId:image.id, slotId:slot.id, targetId:slot.targetId, steps:[`${image.name}: check model, archive contents and integrity`, `Slot ${slot.number}: verify ${slot.name} as the destination again`, 'Install the rootfs, kernel and boot entry through the rescue system', 'Verify the written data before offering a restart']};
}

export function migrationPlan(device, {slots, eraseAcknowledged}) {
	if (device.bootProfile !== 'sd-recovery') throw new Error('Start ODR from the dedicated Recovery SD before changing the internal layout.');
	if (device.migration?.recoveryVerified !== true || device.migration?.emmcFree !== true) throw new Error('The Recovery SD and unused internal storage must be verified first.');
  if (device.layout !== 'legacy') throw new Error('GPT migration is only available for a detected MBR layout.');
  if (!Number.isInteger(slots) || slots < 1 || slots > device.migration.maxSlots) throw new Error('Please choose a slot count supported by this device.');
  if (!eraseAcknowledged) throw new Error('Please confirm the data loss caused by GPT migration.');
  return {type:'migration', slots, steps:[
    'Check the model, bootloader and front processor firmware',
    'Verify the Recovery SD and the running recovery profile again',
    'Release all eMMC users, mounts and open handles; abort if this fails',
    `Create and verify GPT for ${slots} image slots`
  ]};
}

export function storageLabel(device) {
  if(device.emmcStatus==='absent')return 'Not detected';
  if(device.emmcStatus==='ambiguous')return 'Multiple eMMC devices detected';
  if(device.emmcStatus!=='available')return 'Unavailable';
  return 'Available · '+({gpt:'GPT',legacy:'Legacy / MBR'}[device.layout] || 'Unknown partition layout');
}

export function storageCheckText(result) {
  return ({
    'gpt-both':'GPT: both headers and partition lists pass their checksums and agree.',
    'gpt-primary-only':'Only the primary GPT copy passed. The backup needs attention.',
    'gpt-backup-only':'Only the backup GPT copy passed. The primary table needs attention.',
    'gpt-conflict':'Both GPT copies pass their checksums but disagree. Do not choose a copy automatically.',
    'gpt-damaged':'GPT metadata was found, but neither copy could be verified.',
    legacy:'Dream Legacy / MBR confirmed. The Amlogic partition table and the kernel partition names are present.',
    unknown:'No supported Dream partition table could be verified.',
    unreadable:'The internal eMMC could not be read.'
  })[result] || 'Storage check returned an unknown result.';
}
