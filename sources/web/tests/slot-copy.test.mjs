import assert from 'node:assert/strict';
import {test} from 'node:test';

test('A reloaded slot-copy job leads back to its checked image on System SD without starting a write',async()=>{
  let hash='#job',state='failed';
  const nodes=new Map(),get=k=>{
    if(!nodes.has(k))nodes.set(k,{innerHTML:'',handlers:{},addEventListener(n,fn){this.handlers[n]=fn;},insertAdjacentHTML(_,s){this.innerHTML+=s;}});
    return nodes.get(k);
  };
  const old=Object.fromEntries(['document','window','fetch','location'].map(k=>[k,globalThis[k]]));
  const device={mode:'rescue',model:'dreamone',modelLabel:'Dreambox One',bootProfile:'internal',layout:'gpt',slots:[],hardware:{storage:[]}};
  const image={id:'Aa0102',state:'ready',models:['dreamone'],name:'Copy of installed image',profile:'modern'};
  globalThis.window=get('window');globalThis.document={querySelector:get,querySelectorAll:()=>[]};
  globalThis.location={search:'',get hash(){return hash;},set hash(v){hash='#'+v.replace(/^#/,'');}};
  globalThis.fetch=async(path,options={})=>{
    assert.ok(!options.method || options.method==='GET');
    const result=path.endsWith('overview.cgi')?device:path.endsWith('action=image')?{image}:path.endsWith('action=status')?{id:'aa',action:'slot-image',state,log:'Details.'}:null;
    assert.ok(result);return {ok:true,json:async()=>result};
  };
  try{
    const main=get('main');
    await import('../app.mjs?copy=failed');assert.match(main.innerHTML,/No SD card was written/);assert.match(main.innerHTML,/href="#system-sd"/);
    state='complete';
    await import('../app.mjs?copy=ready');assert.match(main.innerHTML,/Continue to System SD/);
    await main.handlers.click({target:{closest:()=>({dataset:{action:'use-slot-copy'}})}});
    assert.equal(hash,'#system-sd');assert.match(main.innerHTML,/Checked image: <strong>Copy of installed image/);
    await import('../app.mjs?copy=reload');assert.match(main.innerHTML,/Checked image: <strong>Copy of installed image/);
  }finally{for(const [k,v] of Object.entries(old)){if(v===undefined)delete globalThis[k];else globalThis[k]=v;}}
});
