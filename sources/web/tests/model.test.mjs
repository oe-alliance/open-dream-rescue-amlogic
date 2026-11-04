import {test} from 'node:test';
import assert from 'node:assert/strict';
import {orderedSlots,requireSlot,flashPlan,migrationPlan,legacyTarget} from '../model.mjs';
import {demoDevice,demoImage} from '../demo.mjs';

test('alle Slots, numerische Reihenfolge und keine doppelten physischen Ziele',()=>{
  const slots=demoDevice().slots;
  assert.equal(orderedSlots(slots).length,6);
  assert.equal(orderedSlots([...slots,{...slots[0],id:'alias'}]).length,6);
  assert.deepEqual(orderedSlots([{...slots[0],number:12},slots[1]]).map(s=>s.number),[2,12]);
});
test('kein stiller Fallback auf einen anderen Slot',()=>{
  assert.throws(()=>requireSlot(demoDevice(),'slot-99','flash'),/no longer available/);
});
test('leerer Slot darf nicht gestartet werden',()=>{
  assert.throws(()=>requireSlot(demoDevice(),'slot-3','boot'),/No bootable/);
});
test('laufendes Rootfs im Live-Test nicht ueberschreiben',()=>{
  const device=demoDevice();device.mode='live-test';
  assert.throws(()=>requireSlot(device,'slot-1','flash'),/running/);
});
test('Image muss vor der Slotfreigabe bereit und modellpassend sein',()=>{
  const device=demoDevice();
  assert.throws(()=>flashPlan(device,null,'slot-2',true),/complete image first/);
  assert.throws(()=>flashPlan(device,demoImage('one','dreamone'),'slot-2',true),/not compatible/);
});
test('Flashplan braucht Bestaetigung und bewahrt exakte Zielidentitaet',()=>{
  const device=demoDevice(),image=demoImage('image','dreamtwo');
  assert.throws(()=>flashPlan(device,image,'slot-2',false),/confirm/);
  assert.equal(flashPlan(device,image,'slot-2',true).targetId,'demo-partition-6');
});

function recoveryDevice(layout='legacy') {
  const device=demoDevice(layout);device.bootProfile='sd-recovery';
  device.migration={maxSlots:5,recoveryVerified:true,emmcFree:true};return device;
}
test('Only a verified single internal Legacy image is preselected',()=>{
  const root={id:'dreambox-rootfs',targetId:'dreambox-rootfs',number:1};
  const d={bootProfile:'internal',layout:'legacy',capabilities:{flash:true},slots:[root]};
  assert.equal(legacyTarget(d),root);
  for(const change of [{bootProfile:'sd-recovery'},{layout:'gpt'},{slots:[]},{capabilities:{flash:false}},
    {slots:[{...root,active:true}]},{slots:[{...root,readOnly:true}]},{slots:[{...root,id:'recovery'}]},
    {slots:[root,{number:2,id:'another',targetId:'another'}]}])assert.equal(legacyTarget({...d,...change}),null);
});
test('GPT rejects internal and unknown origins even with a waiver',()=>{
  for(const bootProfile of ['internal','unknown',undefined]) {
    const device=recoveryDevice();device.bootProfile=bootProfile;
    assert.throws(()=>migrationPlan(device,{slots:4,eraseAcknowledged:true,sdChoice:'skip',skipAcknowledged:true}),/dedicated Recovery SD/);
  }
});
test('GPT requires verified recovery media and unused eMMC',()=>{
  for(const field of ['recoveryVerified','emmcFree']) {
    const device=recoveryDevice();device.migration[field]=false;
    assert.throws(()=>migrationPlan(device,{slots:4,eraseAcknowledged:true}),/must be verified/);
  }
});
test('GPT validates slot count and explicit data loss',()=>{
  const device=recoveryDevice();
  assert.throws(()=>migrationPlan(device,{slots:4}),/data loss/);
  for(const slots of [0,-1,1.5,NaN,6])assert.throws(()=>migrationPlan(device,{slots,eraseAcknowledged:true}),/slot count/);
  assert.equal(migrationPlan(device,{slots:4,eraseAcknowledged:true}).slots,4);
});
test('Normal GPT migration only accepts Legacy/MBR',()=>{
  for(const layout of ['gpt','unknown'])assert.throws(()=>migrationPlan(recoveryDevice(layout),{slots:4,eraseAcknowledged:true}),/only available.*MBR/);
});
