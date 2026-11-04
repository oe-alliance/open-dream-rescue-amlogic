// Independent, file-only FAT16/boot-script/vendor verification.
const fs = require('node:fs');
const path = require('node:path');
const assert = require('node:assert/strict');
const crypto = require('node:crypto');
const [imagePath, model, kind, rescuePath] = process.argv.slice(2);
assert.ok(['one','two'].includes(model)); assert.equal(kind,'recovery');
const bytes = fs.readFileSync(imagePath), prefix=4*1024*1024;
const vendor=path.resolve(process.env.ODR_VENDOR || path.join(__dirname,'vendor'));
const hash=data=>crypto.createHash('sha256').update(data).digest('hex');
assert.equal(bytes.length,36*1024*1024);
assert.deepEqual(bytes.subarray(0,prefix),fs.readFileSync(path.join(vendor,`dream${model}/fip.bin`)));
assert.equal(bytes.readUInt32LE(454),8192); assert.equal(bytes.readUInt32LE(458),65536);
const bpb=bytes.subarray(prefix,prefix+512);
const sector=bpb.readUInt16LE(11),clusterSectors=bpb[13],reserved=bpb.readUInt16LE(14),fats=bpb[16],rootEntries=bpb.readUInt16LE(17),fatSectors=bpb.readUInt16LE(22);
assert.equal(sector,512); assert.ok(clusterSectors>0); assert.equal(fats,2); assert.equal(bpb.subarray(43,54).toString().trim(),'DREAMBOOT');
const fatStart=prefix+reserved*sector,rootStart=fatStart+fats*fatSectors*sector;
const dataStart=rootStart+Math.ceil(rootEntries*32/sector)*sector,clusterSize=clusterSectors*sector;
assert.deepEqual(bytes.subarray(fatStart,fatStart+fatSectors*sector),bytes.subarray(fatStart+fatSectors*sector,fatStart+2*fatSectors*sector));
const files=new Map(); let lfn=[];
for(let i=0;i<rootEntries;i++){
  const row=bytes.subarray(rootStart+i*32,rootStart+(i+1)*32);
  if(!row[0])break;
  if(row[0]===0xe5){lfn=[];continue;}
  if(row[11]===0x0f){const piece=Buffer.concat([row.subarray(1,11),row.subarray(14,26),row.subarray(28,32)]).toString('utf16le').replace(/[\0\uffff].*$/s,'');lfn[(row[0]&31)-1]=piece;continue;}
  if(row[11]&0x18){lfn=[];continue;}
  const short=row.subarray(0,8).toString().trim()+(row.subarray(8,11).toString().trim()?'.'+row.subarray(8,11).toString().trim():'');
  const name=(lfn.length?lfn.join(''):short).toLowerCase();lfn=[];
  const size=row.readUInt32LE(28),blocks=[],seen=new Set();let cluster=row.readUInt16LE(26),remaining=size;
  while(remaining){
    assert.ok(cluster>=2&&cluster<0xfff0&&!seen.has(cluster));seen.add(cluster);
    const offset=dataStart+(cluster-2)*clusterSize,count=Math.min(clusterSize,remaining);
    assert.ok(offset+count<=bytes.length);blocks.push(bytes.subarray(offset,offset+count));remaining-=count;
    cluster=bytes.readUInt16LE(fatStart+cluster*2);
  }
  assert.ok(cluster>=0xfff8);assert.ok(!files.has(name));files.set(name,Buffer.concat(blocks));
}
assert.deepEqual([...files.keys()].sort(),['autoexec.img',`dream${model}.dtb`,'rescue.bootimg','u-boot.bin'].sort());
assert.deepEqual(files.get('rescue.bootimg'),fs.readFileSync(rescuePath));
assert.deepEqual(files.get(`dream${model}.dtb`),fs.readFileSync(path.join(vendor,`dream${model}.dtb`)));
assert.deepEqual(files.get('u-boot.bin'),fs.readFileSync(path.join(vendor,`dream${model}/u-boot.bin`)));
const crc32=data=>{let crc=0xffffffff;for(const byte of data){crc^=byte;for(let i=0;i<8;i++)crc=(crc>>>1)^(0xedb88320&-(crc&1));}return (~crc)>>>0;};
const script=files.get('autoexec.img'),header=Buffer.from(script.subarray(0,64)),payload=script.subarray(64);
header.fill(0,4,8);assert.equal(crc32(header),script.readUInt32BE(4));assert.equal(crc32(payload),script.readUInt32BE(24));
assert.equal(script.readUInt32BE(0),0x27051956);assert.equal(script.readUInt32BE(12),payload.length);
assert.equal(payload.readUInt32BE(4),0);assert.equal(payload.readUInt32BE(0),payload.length-8);
assert.deepEqual([...script.subarray(28,32)],[5,22,6,0]);
const source=payload.subarray(8).toString();
assert.doesNotMatch(source,/^\s*(amlmmc\s+write|store\s+dtb\s+write|saveenv)/m);
assert.match(source,/if fatload mmc 0:1/);assert.match(source,/\n\s+bootm \$\{loadaddr\}/);
assert.doesNotMatch(source,/mmc 1|imgread|recovery_from_flash|saveenv|store dtb write|amlmmc write/);
const recovery=files.get('rescue.bootimg');
const command=recovery.subarray(64,576).toString().replace(/\0.*$/s,'');
assert.match(command,/(?:^| )odr.sd_abi=1(?: |$)/);
assert.ok(command.includes(`odr.boot=sd odr.model=${model}`));
assert.doesNotMatch(command,/odr.boot=internal/);
console.log(JSON.stringify({imagePath,model,kind,bytes:bytes.length,sha256:hash(bytes),originalFip:true,fatCopiesMatch:true,files:[...files].map(([name,data])=>({name,bytes:data.length,sha256:hash(data)})),scriptHeaderCRC:true,scriptDataCRC:true,automaticEmmcWrites:false,hardwareBootTested:false},null,2));
