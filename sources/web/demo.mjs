// Development fixture only. No block devices, flash commands, reboot or networking.
export function demoDevice(layout = 'gpt') {
  const slots=(layout === 'legacy' ? ['DreamOS · Legacy'] : ['DreamOS · Legacy','Community Image','Empty slot','Test image','Empty slot','Archived image']).map((name,index)=>({id:`slot-${index+1}`,targetId:`demo-partition-${index+5}`,number:index+1,name,size:'2.8 GB',active:index===0,bootable:!name.startsWith('Empty'),readOnly:false}));
  return {model:'dreamtwo',modelLabel:'Dreambox Two',mode:'demo',layout,version:'New build · preview',address:'Sample device',readOnly:true,
    wifi:{state:'ready',mode:'sta',ssid:'Gaming_5G',password:'',address:'192.168.2.216',message:'Connected to Gaming_5G. This page is reachable at http://192.168.2.216/.'},
    wifiScan:[{ssid:'Gaming_5G',signal:-52,security:'WPA2',supported:true},{ssid:'Gaming_2G',signal:-68,security:'WPA2',supported:true},{ssid:'Guest network',signal:-81,security:'WPA2',supported:true}],
    health:{uptimeSeconds:93784,load:[0.12,0.08,0.04],temperatureC:47.2,root:{totalBytes:1073741824,availableBytes:801112064}},
    hardware:{memory:{totalBytes:4294967296,availableBytes:3028287488},network:[{name:'wlan0',wireless:true,state:'up',mac:'02:00:5E:10:00:01',addresses:['192.168.2.216']},{name:'eth0',wireless:false,state:'down',mac:'02:00:5E:10:00:02',addresses:[]}],storage:[{id:'mmcblk0',type:'MMC',name:'eMMC',bytes:8589934592},{id:'mmcblk1',type:'SD',name:'Recovery SD',bytes:17179869184}],identity:{available:true,printedSerial:'ODR-DEMO-0001',serial:'DEMO0001',productionDate:'2026-01-01',mid:'demo'}},
    ethernet:{mode:'auto',speed:0,duplex:'',fallback:''},
    bootMenu:{available:true,valid:true,editable:true,source:'/data/bootconfig.txt',error:'',count:slots.length+1,default:0,timeout:5,
      entries:[...slots.map((slot,index)=>({title:slot.name,partition:index+5,recovery:false,default:index===0})),{title:'Dreambox Recovery',partition:0,recovery:true,default:false}]},
    firmware:{bootloader:'Version not yet checked',frontprocessor:'Version not yet checked'},
    sd:{present:true,id:'demo-sd',label:'SD card · 16 GB (sample)'},migration:{maxSlots:5},
    slots};
}

export const demoCatalog = [
  {id:'community-stable',name:'Community Image',version:'Stable · sample',profile:'modern',models:['dreamone','dreamtwo']},
  {id:'community-test',name:'Community Image',version:'Development · sample',profile:'modern',models:['dreamone','dreamtwo']},
  {id:'dreamos-legacy',name:'DreamOS',version:'Legacy · sample',profile:'legacy',models:['dreamtwo']}
];

export function demoImage(name, model, profile = 'unknown') {
  return {id:'demo-image',name,models:[model],profile,state:'ready',demo:true};
}
