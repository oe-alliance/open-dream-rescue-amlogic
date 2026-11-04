import assert from 'node:assert/strict';
import {test} from 'node:test';

// Drive the shipped event handlers; all HTTP responses are local fixtures.
test('Recovery SD service: hidden until unlocked, preflight, cancel, confirm and finish',async()=>{
  const nodes=new Map(),posts=[];
  let hash='#gpt',accept=false,phase='idle',sequence=0;
  const mmc={id:'mmcblk0',type:'MMC',cid:'a'.repeat(32)};
  const device={mode:'rescue',bootProfile:'sd-recovery',layout:'gpt',emmcStatus:'available',slots:[],token:'session',hardware:{storage:[mmc]},capabilities:{legacyRestore:false}};
  const bootloader={id:'bootloader-one',type:'bootloader',version:'original',bytes:1655296,sha256:'b'.repeat(64)};
  const node=name=>{
    if(!nodes.has(name))nodes.set(name,{innerHTML:'',events:{},addEventListener(k,f){this.events[k]=f;},insertAdjacentHTML(_,s){this.innerHTML+=s;},querySelector(){return null;},showModal(){queueMicrotask(()=>{this.returnValue=accept?'confirm':'cancel';this.events.close();});}});
    return nodes.get(name);
  };
  const original=Object.fromEntries(['window','document','location','fetch'].map(k=>[k,globalThis[k]]));
  globalThis.window=node('window');globalThis.document={querySelector:node,querySelectorAll:()=>[]};
  globalThis.location={search:'',get hash(){return hash;},set hash(v){hash='#'+v.replace(/^#/,'');}};
  globalThis.fetch=async(path,options={})=>{
    let value;
    if(path.includes('overview.cgi'))value=device;
    else if(options.method==='POST'){
      assert.equal(options.headers['X-ODR-Token'],'session');
      const body=Object.fromEntries(options.body);posts.push(body);sequence++;phase=body.action;
      value={action:phase,state:'running',id:String(sequence)};
    }else if(path.includes('action=firmware-catalog'))value={entries:[bootloader]};
    else if(path.includes('action=firmware-ready'))value={firmware:bootloader};
    else if(path.includes('action=rescue-catalog'))value={entries:[{type:'rescue'}],installed:true};
    else if(path.includes('action=status'))value={action:phase,state:phase==='idle'?'idle':'complete',id:phase==='idle'?'':String(sequence),log:''};
    else throw Error('Unexpected fetch: '+path);
    return {ok:true,json:async()=>structuredClone(value)};
  };
  const main=node('main'),click=action=>main.events.click({target:{closest:()=>({dataset:{action}})}});
  try{
    await import('../app.mjs?service=locked');
    assert.match(main.innerHTML,/GPT recovery/);assert.doesNotMatch(main.innerHTML,/Check Legacy restoration/);
    device.capabilities.legacyRestore=true;await import('../app.mjs?service=unlocked');
    assert.match(main.innerHTML,/Check Legacy restoration/);assert.doesNotMatch(main.innerHTML,/data-action="restore-legacy"/);
    await click('legacy-check');assert.equal(posts.length,1);assert.equal(posts[0].action,'legacy-check');assert.equal(posts[0].erase,undefined);
    await new Promise(r=>setTimeout(r,1150));assert.match(main.innerHTML,/Legacy restoration check passed/);
    await click('restore-legacy');assert.equal(posts.length,1);
    accept=true;await click('restore-legacy');assert.deepEqual(posts[1],{action:'restore-legacy',target:'mmcblk0',cid:mmc.cid,confirmed:'yes',erase:'MBR'});
    await new Promise(r=>setTimeout(r,1150));assert.match(main.innerHTML,/Legacy \/ MBR restored/);assert.match(main.innerHTML,/Remove the Recovery SD/);
    // The firmware gate is read-only; only an eligible receiver gets the erase button.
    hash='#gpt';device.layout='legacy';device.capabilities.migration=false;
    device.migration={firmwareBlocker:'Update Bootloader in Maintenance > Device firmware before converting to GPT.'};
    await import('../app.mjs?service=firmware-blocked');
    assert.match(main.innerHTML,/GPT conversion is blocked/);
    assert.match(main.innerHTML,/data-action="firmware"/);
    assert.doesNotMatch(main.innerHTML,/data-action="convert-gpt"/);
    device.capabilities.migration=true;device.migration.firmwareBlocker='';
    await import('../app.mjs?service=firmware-ready');
    assert.match(main.innerHTML,/data-action="convert-gpt"/);
    assert.equal(posts.length,2);
    device.capabilities.firmware=true;device.modelLabel='Dreambox One';
    device.firmware={bootloader:'Installed U-Boot version unknown.',bootloaderSupported:true,bootloaderSha256:'',frontprocessor:'1.15'};
    for(const profile of ['internal','sd-recovery']){
      phase='idle';hash='#firmware';device.bootProfile=profile;
      await import('../app.mjs?unlisted='+profile);await click('refresh-firmware');
      assert.match(main.innerHTML,/Installed U-Boot version unknown/);
      assert.match(main.innerHTML,/<button data-action="install-firmware">/);
      const count=posts.length;accept=false;await click('install-firmware');assert.equal(posts.length,count);
      accept=true;await click('install-firmware');
      assert.deepEqual(posts[count],{action:'firmware-update',target:bootloader.id,cid:mmc.cid,confirmed:'yes'});
      await new Promise(r=>setTimeout(r,1150));
    }
  }finally{for(const [k,v] of Object.entries(original)){if(v===undefined)delete globalThis[k];else globalThis[k]=v;}}
});
