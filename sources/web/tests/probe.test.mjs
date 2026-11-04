import {test} from 'node:test';
import assert from 'node:assert/strict';
import {mkdirSync,writeFileSync} from 'node:fs';
import {join,resolve,dirname} from 'node:path';
import {fileURLToPath} from 'node:url';
import {execFileSync} from 'node:child_process';

const root=resolve(dirname(fileURLToPath(import.meta.url)),'..');
const shell=process.env.TEST_SH || (process.platform==='win32'?'C:/Program Files/Git/bin/bash.exe':'/bin/sh');
function fixture(name, partitions, withSd=true){
  const base=join(root,'.test-output',`${process.pid}-${name}`);
  const put=(file,text)=>{const full=join(base,file);mkdirSync(dirname(full),{recursive:true});writeFileSync(full,text);};
  put('proc/stb/info/model','two\n');
  put('proc/self/mountinfo','30 20 179:5 / / rw - ext4 /dev/mmcblk0p5 rw\n');
  put('sys/class/block/mmcblk0/device/type','MMC\n');
  if(withSd)put('sys/class/block/mmcblk1/device/type','SD\n');
  for(const number of partitions){
    const part=`sys/class/block/mmcblk0p${number}/`;
    put(part+'partition',`${number}\n`);put(part+'dev',`179:${number}\n`);put(part+'size','5872025\n');
    put(part+'uevent',`PARTNAME=dreambox-rootfs${number===5?'':number-5}\n`);
  }
  const run=(method='GET')=>execFileSync(shell,[join(root,'cgi-bin/overview.cgi').replaceAll('\\','/')],{encoding:'utf8',env:{...process.env,REQUEST_METHOD:method,RESCUE_SYS_ROOT:join(base,'sys').replaceAll('\\','/'),RESCUE_PROC_ROOT:join(base,'proc').replaceAll('\\','/')}});
  return {run,state:()=>JSON.parse(run().split(/\r?\n\r?\n/)[1])};
}
test('CGI liest sechs physische Slots einschliesslich p10 ohne Ein-Zeichen-Parser',()=>{
  const state=fixture('six-slots',[10,5,7,8,9,6]).state();
  assert.equal(state.model,'dreamtwo');assert.equal(state.layout,'gpt');assert.equal(state.slots.length,6);
  assert.equal(state.slots[5].id,'mmcblk0p10');assert.equal(state.slots[0].active,true);
  assert.equal(state.slots[1].active,false);assert.equal(state.sd.present,true);
  assert.equal(state.mode,'live-test');assert.equal(state.readOnly,true);
  assert.ok(state.slots.every(slot=>slot.readOnly&&!slot.bootable));
});
test('CGI erfindet ohne Slot-/SD-Nachweis keine Ziele',()=>{
  const state=fixture('empty',[],false).state();
  assert.deepEqual(state.slots,[]);assert.equal(state.sd.present,false);assert.equal(state.layout,'unknown');
});
test('CGI besitzt keinen schreibenden POST-Pfad',()=>{
  const output=fixture('post',[]).run('POST');
  assert.match(output,/Method not supported/);assert.doesNotMatch(output,/"slots"/);
});
