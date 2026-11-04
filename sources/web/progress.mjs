const phaseLabels={upload:'Uploading image',download:'Downloading image',sd:'Preparing and verifying the SD card',firmwarecheck:'Checking firmware and receiver compatibility',firmwarewrite:'Updating firmware',firmwareverify:'Verifying firmware',backup:'Creating backup',checking:'Checking archive and kernel',formatting:'Preparing the selected slot',extracting:'Installing image files',verifying:'Verifying installed files',finalizing:'Checking filesystem and boot configuration'};
const mib=value=>`${(value/1048576).toFixed(1)} MiB`;

export function progressView(job) {
  if(job.action==='migrate')return {label:'Converting internal storage',percent:null,amount:'Keep the receiver powered on and the Recovery SD inserted.',speed:''};
  if(job.action==='network')return {label:'Applying Ethernet settings',percent:null,amount:'The connection may briefly drop while the link is renegotiated.',speed:''};
  const progress=job.progress || {};
  const phase=progress.phase || (job.state==='uploading'?'upload':job.action==='download'?'download':job.action==='sd'?'sd':job.action==='backup'?'backup':['firmware-download','rescue-download'].includes(job.action)?'download':['firmware-update','rescue-update'].includes(job.action)?'firmwarewrite':'checking');
  const transfer=['upload','download'].includes(phase);
  const backup=phase==='backup';
  const done=Number.isSafeInteger(progress.doneBytes) && progress.doneBytes>=0 ? progress.doneBytes : 0;
  const total=Number.isSafeInteger(progress.totalBytes) && progress.totalBytes>0 ? progress.totalBytes : 0;
  const elapsed=Number.isFinite(progress.elapsedMs) && progress.elapsedMs>0 ? progress.elapsedMs/1000 : 0;
  return {
    label:phase==='download' && ['firmware-download','rescue-download'].includes(job.action)?(job.action==='rescue-download'?'Downloading Open Dream Rescue':'Downloading firmware'):phaseLabels[phase] || 'Working',
    percent:transfer && total>=done && total>0 ? Math.min(100,done/total*100) : null,
    amount:transfer ? total>=done && total>0 ? `${mib(done)} of ${mib(total)}` : `${mib(done)} transferred` : backup && done>0 ? `${mib(done)} processed` : 'This step may take a few minutes.',
    speed:(transfer || backup) && elapsed>=1 && done>0 ? `${mib(done/elapsed)}/s` : ''
  };
}

// Render terminal updates as plain UTF-8 text. Formatting tools overwrite their
// counters with backspaces/CR; those control bytes must not appear as boxes.
export function terminalText(value) {
  const text=String(value || '').replace(/\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)/g,'').replace(/\x1b\[[0-?]*[ -/]*[@-~]/g,'');
  const lines=[];let cells=[],cursor=0;
  for(const character of text) {
    if(character==='\n'){lines.push(cells.join('').trimEnd());cells=[];cursor=0;}
    else if(character==='\r')cursor=0;
    else if(character==='\b')cursor=Math.max(0,cursor-1);
    else if(character==='\t'){const end=(Math.floor(cursor/8)+1)*8;while(cursor<end)cells[cursor++]=' ';}
    else if(character.codePointAt(0)>=32 && !/[\x7f-\x9f]/.test(character))cells[cursor++]=character;
  }
  lines.push(cells.join('').trimEnd());return lines.join('\n');
}
