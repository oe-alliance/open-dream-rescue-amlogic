import assert from 'node:assert/strict';
import {test} from 'node:test';

// Exercise the v1.2 system pages and the support-bundle action.
test('Health, boot menu, TV tools and support bundle render through the shipped UI', async () => {
  const nodes = new Map();
  let hash = '#health';
  const node = name => {
    const key = name.startsWith('#') ? name.slice(1) : name;
    if (!nodes.has(key)) nodes.set(key, {
      innerHTML:'', textContent:'', value:'', hidden:false, disabled:false, placeholder:'',
      events:{}, addEventListener(type, callback){this.events[type]=callback;},
      insertAdjacentHTML(_, html){this.innerHTML += html;},
      querySelector(selector){return nodes.get(selector?.replace(/^#/, '')) || null;},
      setAttribute(){}, showModal(){}, close(){}, remove(){},
    });
    return nodes.get(key);
  };
  for (const name of ['main','support-result','menu-text','device-model','mode-banner','connection','notice','library-list','backup-list','history-list','library-count','backup-count','history-count']) node(name);
  const original = Object.fromEntries(['window','document','location','fetch'].map(key => [key, globalThis[key]]));
  const device = {
    mode:'rescue', model:'dreamtwo', modelLabel:'Dreambox Two', version:'1.2', layout:'gpt', bootProfile:'internal', readOnly:false, token:'session',
    slots:[], wifi:{state:'ready',mode:'sta',ssid:'Home',password:'',address:'192.168.2.10',message:''},
    capabilities:{support:true,screenshot:true,remote:true,networkTest:true,menuEdit:true,backup:true,library:true,backupLibrary:true,history:true,shutdown:false},
    slots:[{id:'mmcblk0p5',targetId:'mmcblk0p5',number:5,name:'First image',readOnly:false,bootable:true}],
    health:{uptimeSeconds:7200,load:[0.1,0.2,0.3],temperatureC:41.5,root:{totalBytes:1024*1024*1024,availableBytes:512*1024*1024}},
    bootMenu:{available:true,valid:true,editable:true,source:'/data/bootconfig.txt',error:'',count:2,default:0,timeout:5,entries:[
      {title:'First image',partition:5,recovery:false,default:true},
      {title:'Dreambox Recovery',partition:0,recovery:true,default:false}
    ]},
    hardware:{memory:{totalBytes:4*1024*1024*1024,availableBytes:3*1024*1024*1024},network:[],storage:[{id:'mmcblk0',type:'MMC',cid:'a'.repeat(32),name:'eMMC',bytes:8*1024*1024*1024}]},
    firmware:{frontprocessor:'1.14'}, ethernet:{mode:'auto',speed:0,duplex:'',fallback:''}
  };
  const menuText = 'default=0\ntimeout=5\n[First image]\ncmd=ext4load mmc 1:5 1080000 /boot/kernel.img;bootm 1080000;\n';
  globalThis.window = node('window');
  globalThis.document = {querySelector:node, querySelectorAll:() => []};
  globalThis.location = {search:'', protocol:'http:', get hash(){return hash;}, set hash(value){hash = '#' + value.replace(/^#/,'');}};
  globalThis.fetch = async (path, options = {}) => {
    let value;
    if (path.endsWith('overview.cgi')) value = device;
    else if (path.includes('action=menu')) value = {text:menuText};
    else if (path.includes('action=library')) value = {entries:[{id:'Aa0102',name:'Saved image',model:'two',profile:'modern',bytes:4096,created:1700000000}]};
    else if (path.includes('action=backup-library')) value = {entries:[{id:'a'.repeat(32),name:'Slot 5 backup',kind:'image',model:'two',bytes:2048,created:1700000000}]};
    else if (path.includes('action=history')) value = {entries:[{time:'2026-12-08T00:00:00Z',id:'a'.repeat(32),action:'flash',state:'complete',target:'mmcblk0p5'}]};
    else if (path.includes('action=support')) value = {support:{id:'a'.repeat(32),bytes:4096,sha256:'b'.repeat(64)}};
    else if (options.method === 'POST') value = {state:'running',id:'job',action:'remote'};
    else if (path.includes('action=status')) value = {state:'idle',id:'',action:'',log:''};
    else throw Error('Unexpected fetch: ' + path);
    return {ok:true,json:async() => structuredClone(value)};
  };
  try {
    const main = node('main');
    await import('../app.mjs?tools=health');
    assert.match(main.innerHTML, /System health/);
    assert.match(main.innerHTML, /Network tests/);
    assert.match(main.innerHTML, /Test gateway/);
    assert.doesNotMatch(main.innerHTML, /Open system<\/a>/);

    hash = '#bootmenu';
    await import('../app.mjs?tools=bootmenu');
    assert.match(main.innerHTML, /Raw configuration/);
    assert.match(main.innerHTML, /First image/);
    await new Promise(resolve => setTimeout(resolve, 10));
    assert.equal(node('menu-text').value, menuText);

    hash = '#tv';
    await import('../app.mjs?tools=tv');
    assert.match(main.innerHTML, /Virtual remote/);
    assert.match(main.innerHTML, /data-key="up"/);
    assert.match(main.innerHTML, /action=screenshot/);

    hash = '#support';
    await import('../app.mjs?tools=support');
    assert.match(main.innerHTML, /Create support bundle/);
    await main.events.click({target:{closest:() => ({dataset:{action:'create-support'}})}});
    assert.match(node('support-result').innerHTML, /Support bundle ready/);
    assert.match(node('support-result').innerHTML, /action=support-file/);

    hash = '#library';
    await import('../app.mjs?tools=library');
    await new Promise(resolve => setTimeout(resolve, 15));
    assert.match(main.innerHTML, /Saved images/);
    assert.match(main.innerHTML, /Saved backups/);
    assert.match(node('library-list').innerHTML, /Saved image/);
    assert.match(node('backup-list').innerHTML, /Slot 5 backup/);
    assert.match(node('backup-list').innerHTML, /action=backup-library-file/);

    hash = '#history';
    await import('../app.mjs?tools=history');
    await new Promise(resolve => setTimeout(resolve, 15));
    assert.match(main.innerHTML, /Recent operations/);
    assert.match(node('history-list').innerHTML, /flash/);
    assert.match(node('history-list').innerHTML, /mmcblk0p5/);
  } finally {
    for (const [key, value] of Object.entries(original)) {
      if (value === undefined) delete globalThis[key]; else globalThis[key] = value;
    }
  }
});
