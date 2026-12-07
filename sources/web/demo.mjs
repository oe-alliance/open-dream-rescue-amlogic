// Development fixture only. No block devices, flash commands, reboot or networking.
export function demoDevice(layout = 'gpt') {
  return {model:'dreamtwo',modelLabel:'Dreambox Two',mode:'demo',layout,version:'New build · preview',address:'Sample device',readOnly:true,
    wifi:{state:'ready',mode:'sta',ssid:'Gaming_5G',password:'',address:'192.168.2.216',message:'Connected to Gaming_5G. This page is reachable at http://192.168.2.216/.'},
    firmware:{bootloader:'Version not yet checked',frontprocessor:'Version not yet checked'},
    sd:{present:true,id:'demo-sd',label:'SD card · 16 GB (sample)'},migration:{maxSlots:5},
    slots:(layout === 'legacy' ? ['DreamOS · Legacy'] : ['DreamOS · Legacy','Community Image','Empty slot','Test image','Empty slot','Archived image']).map((name,index)=>({id:`slot-${index+1}`,targetId:`demo-partition-${index+5}`,number:index+1,name,size:'2.8 GB',active:index===0,bootable:!name.startsWith('Empty'),readOnly:false}))};
}

export const demoCatalog = [
  {id:'community-stable',name:'Community Image',version:'Stable · sample',profile:'modern',models:['dreamone','dreamtwo']},
  {id:'community-test',name:'Community Image',version:'Development · sample',profile:'modern',models:['dreamone','dreamtwo']},
  {id:'dreamos-legacy',name:'DreamOS',version:'Legacy · sample',profile:'legacy',models:['dreamtwo']}
];

export function demoImage(name, model, profile = 'unknown') {
  return {id:'demo-image',name,models:[model],profile,state:'ready',demo:true};
}
