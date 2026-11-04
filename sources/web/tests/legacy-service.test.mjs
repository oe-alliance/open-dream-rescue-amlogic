import assert from 'node:assert/strict';
import {test} from 'node:test';

// Drive the shipped event handlers; all HTTP responses are local fixtures.
test('Recovery SD service: hidden until unlocked, preflight, cancel, confirm and finish',async()=>{
  const nodes=new Map(),posts=[];
  let hash='#gpt',accept=false,phase='idle',sequence=0;
  const mmc={id:'mmcblk0',type:'MMC',cid:'a'.repeat(32)};
  const device={mode:'rescue',bootProfile:'sd-recovery',layout:'gpt',emmcStatus:'available',slots:[],token:'session',hardware:{storage:[mmc]},capabilities:{legacyRestore:false}};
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
    }else if(path.includes('action=status'))value={action:phase,state:phase==='idle'?'idle':'complete',id:phase==='idle'?'':String(sequence),log:''};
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
  }finally{for(const [k,v] of Object.entries(original)){if(v===undefined)delete globalThis[k];else globalThis[k]=v;}}
});
