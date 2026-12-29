import {test} from 'node:test';
import assert from 'node:assert/strict';
import {SERVICES,classify,parseFirmwareLine,makeReport,COMMANDS} from '../diagnostics.js';
const service=(index,status='found')=>({id:SERVICES[index].id,status,characteristics:[]});
test('UART only identified from service evidence',()=>assert.equal(classify([service(2)]).kind,'uart'));
test('Mesh only and FFF0 alone are distinguished',()=>{assert.equal(classify([service(0)]).kind,'mesh');assert.equal(classify([service(3)]).kind,'unknown');assert.equal(classify([service(1),service(3)]).kind,'mesh-feasy')});
test('Both protocols are ambiguous, no unsupported-device assertion',()=>{assert.equal(classify([service(1),service(2)]).kind,'ambiguous');assert.equal(classify([service(2,'unavailable')]).kind,'unknown')});
test('Firmware response parsing only includes diagnostic counters',()=>{const result=parseFirmwareLine('MESH {"bt":1,"cfg":1,"paired":2,"tx":8,"tx_err":0,"rx":5,"node":"0x0001","slots":[{"addr":"0x2","on":1},{"addr":"0x3","on":0}],"key":"PRIVATE"}');assert.deepEqual(result,{type:'mesh',value:{bt:1,cfg:1,tx:8,tx_err:0,rx:5,paired:2,online:1}})});
test('scan with spaces names preserves structured fields',()=>{const r=parseFirmwareLine('SCAN_DEV 0 A1:B2:C3:D4:E5:F6 rssi=-55 bearer=PB-GATT name=Lamp With Space brand=nanlite model=PavoTube II 6C manual=0 radio=0000 pairable=1 proxy=0000 net=- ver=0-0:2 restore=0');assert.equal(r.value.model,'PavoTube II 6C');assert.equal(r.value.brand,'nanlite');assert.equal(r.value.rssi,-55);assert.equal(r.value.pairable,true);assert.ok(!JSON.stringify(r).includes('A1:B2'))});
test('scan count zero and malformed messages are explicit',()=>{assert.deepEqual(parseFirmwareLine('SCAN_COUNT 0'),{type:'count',value:0});assert.equal(parseFirmwareLine('STATE {oops').type,'invalid');assert.equal(parseFirmwareLine('I (100) unrelated debug log'),null)});
test('firmware command allow-list omits mutating operations',()=>{assert.deepEqual(COMMANDS,['STATE','MESH STATUS','MESH SCAN ON','MESH SCAN LIST','MESH SCAN OFF','MESH TEST LIST']);assert.ok(!COMMANDS.some(x=>/PAIR |RESET|KEY|POWER/.test(x)))});
test('export removes device id/name, raw logs, addresses, and keys',()=>{const r=makeReport({ble:{name:'PRIVATE_NAME',id:'PRIVATE_ID',raw:'PRIVATE_RAW',connected:true,services:[service(2)]},firmware:{mesh:{paired:2,net_key:'PRIVATE_KEY',online:1},devices:[{index:0,model:'PRIVATE_MODEL',brand:'nanlite',mac:'A1:B2:C3:D4:E5:F6',bearer:'PB-GATT',rssi:-49,pairable:true}]},notes:'MAC A1:B2:C3:D4:E5:F6',date:new Date('2026-12-28T00:00:00Z')});let str=JSON.stringify(r);for(const bad of ['PRIVATE_NAME','PRIVATE_ID','PRIVATE_RAW','PRIVATE_KEY','PRIVATE_MODEL','A1:B2:C3:D4:E5:F6'])assert.ok(!str.includes(bad));assert.equal(r.browser_ble.protocol,'uart');assert.equal(r.firmware_serial.scan_devices[0].brand,'nanlite');assert.match(r.notes,/redacted/)});
import {uartReadBrightness,validateBrightnessResponse,hex,cleanProbes} from '../diagnostics.js';
import {CATALOG} from '../catalog.js';
test('fixture catalog offers brand-series-model and includes requested series',()=>{assert.ok(CATALOG['Amaran 艾蒙拉'].Ace.includes('Ace 25c'));assert.ok(CATALOG['Godox 神牛'].ML.includes('ML100Bi'));assert.ok(CATALOG['Nanlite 南光'].PavoTube.includes('PavoTube II 6C'));assert.ok(CATALOG['NANLUX 南光专业影视'].Evoke.includes('Evoke 600C'))});
test('UART read-only query matches reference frame and response validates checksum and sequence',()=>{const tx=uartReadBrightness(6);assert.equal(hex(tx),'fa550011010601010100000000016b0d0a');const rx=Uint8Array.from([0xfa,0x55,0,17,1,6,2,1,1,0,50,0,0,0,0,13,10]);const checksum=rx.slice(0,13).reduce((a,b)=>a+b,1);rx[13]=checksum>>8;rx[14]=checksum&255;assert.deepEqual(validateBrightnessResponse(rx,6),{brightness_pct:50,sequence:6});assert.equal(validateBrightnessResponse(rx,7),null);rx[10]=51;assert.equal(validateBrightnessResponse(rx,6),null)});
test('probe report never exports arbitrary received data or claims an unsent query',()=>{const p=cleanProbes([{kind:'uart_brightness',status:'error',sequence:6,sent:false,raw:'PRIVATE'},{kind:'uart_brightness',status:'ok',sequence:6,sent:true,brightness:30,rx:'SECRET'}]);assert.equal(p[0].tx_hex,undefined);assert.equal(p[1].brightness_percent,30);assert.ok(!JSON.stringify(p).includes('SECRET'));assert.equal(p[1].tx_hex,hex(uartReadBrightness(6)))});
import {readFileSync} from 'node:fs';
import {NANLITE_FIRMWARE_MODELS,isKnownCatalogModel,modelEvidence} from '../catalog.js';
test('Nanlite catalog exactly mirrors the 46 named native profiles',()=>{
 const native=readFileSync(new URL('../../main/nanlite.c',import.meta.url),'utf8').split('const nanlite_model_t nanlite_models[] = {')[1].split('};')[0];
 const models=[...native.matchAll(/\{NANLITE_\w+,\s*\{"([^"]+)"/g)].map(x=>x[1]);
 assert.equal(models.length,46);assert.deepEqual(NANLITE_FIRMWARE_MODELS,models);
 assert.ok(models.every(isKnownCatalogModel));
 assert.equal(modelEvidence('Nanlite 南光','PavoTube II 6C').status,'documented-dual');
 assert.equal(modelEvidence('Nanlite 南光','PavoTube 30C').status,'legacy-no-direct-ble');
 assert.equal(modelEvidence('Nanlite 南光','FS-300B').status,'documented-mesh');
 assert.equal(modelEvidence('Nanlite 南光','FC-500B').status,'firmware-candidate');
 assert.equal(modelEvidence('NANLUX 南光专业影视','Dyno 650C').status,'survey-only');
});
test('schema 3 captures native BLE-UART and transport while denying private identity fields',()=>{
 const st=parseFirmwareLine('STATE {"frames":10,"model":"PavoTube II 6C","manual":1,"min_k":2700,"max_k":7500,"transport":"nanlite-uart","address":"secret"}');
 const scan=parseFirmwareLine('SCAN_DEV 0 A1:B2:C3:D4:E5:F6 rssi=-55 bearer=BLE-UART name=PRIVATE_NAME brand=nanlite model=PavoTube II 6C manual=1 radio=0000 pairable=1 proxy=0ABC net=other ver=2700-7500:1 restore=0');
 const report=makeReport({brand:'Nanlite 南光',fixtureModel:'PavoTube II 6C',firmware:{state:st.value,devices:[scan.value]}});
 assert.equal(report.schema,3);
 assert.equal(report.declared_model_evidence,'documented-dual');
 assert.deepEqual(report.firmware_serial.state,{frames:10,transport:'nanlite-uart',model:'PavoTube II 6C',manual:true,min_k:2700,max_k:7500});
 assert.equal(report.firmware_serial.scan_devices[0].bearer,'BLE-UART');
 assert.equal(report.firmware_serial.scan_devices[0].network,'other');
 assert.deepEqual(report.firmware_serial.scan_devices[0].live_profile,{min_k:2700,max_k:7500,kind:1});
 for(const secret of ['PRIVATE_NAME','A1:B2:C3:D4:E5:F6','0ABC','secret'])assert.ok(!JSON.stringify(report).includes(secret));
 const invalid=parseFirmwareLine('STATE {"model":"PRIVATE_NAME","transport":"unknown-device","manual":99,"min_k":999999}');
 assert.deepEqual(invalid.value,{});
});
import {SIDUS_PRODUCT_CODES,decodeInfoValue,parseAdvertisement,mergeAdvertisement,identifyFixture,cleanIdentity} from '../diagnostics.js';
const view = s => {const b=new TextEncoder().encode(s);return new DataView(b.buffer)};
test('native SIDUS product codes exactly match C profile code table',()=>{
 const native=readFileSync(new URL('../../main/amaran_profile.c',import.meta.url),'utf8');
 const profiles=Object.fromEntries([...native.split('static const char *const product_codes')[0].matchAll(/\[(AMARAN_\w+)\]\s*=\s*\{"([^"]*)"/g)].map(x=>[x[1],x[2]]));
 const codes=Object.fromEntries([...native.split('static const char *const product_codes')[1].split('};')[0].matchAll(/\[(AMARAN_\w+)\]\s*=\s*"([^"]+)"/g)].map(x=>[x[2],profiles[x[1]]]));
 assert.deepEqual(SIDUS_PRODUCT_CODES,codes);assert.equal(codes['400U5'],'Ace 25c');assert.equal(codes['400T5'],'Ace 25x');
});
test('SLCK Light cannot confirm an Ace model and declaration never supplies evidence',()=>{
 const ble={localName:'SLCK Light',declaredAtConnect:{brand:'Amaran 艾蒙拉',model:'Ace 25x'}};
 assert.equal(cleanIdentity(ble).status,'brand-only');assert.equal(cleanIdentity(ble).model,null);
});
test('provisioning advertisement provides known product candidate without exposing MAC suffix',()=>{
 const suffix='ABCDEF';const a=mergeAdvertisement({},parseAdvertisement({name:'SLCK Light',serviceData:new Map([[SERVICES[0].id,view('400U5-'+suffix+'abcd')]])}));
 assert.deepEqual(a.productCodes,['400U5']);assert.equal(a.sidusHint,true);
 const identity=cleanIdentity({localName:'SLCK Light',advertisement:a});assert.equal(identity.status,'candidate');assert.equal(identity.model,'Ace 25c');assert.ok(!JSON.stringify(identity).includes(suffix));
 assert.equal(parseAdvertisement({serviceData:new Map([[SERVICES[0].id,view('400U5-invalid!!!!')]])}).productCodes.length,0);
});
test('DIS manufacturer, model and firmware distinguish self-reported from candidate',()=>{
 const info={model:{status:'ok',value:decodeInfoValue(view('Ace 25c\0'))},manufacturer:{status:'ok',value:'amaran'},firmware:{status:'ok',value:'v1.2.3'}};
 const identity=cleanIdentity({info,localName:'SLCK Light'});
 assert.equal(identity.status,'device-reported');assert.equal(identity.model,'Ace 25c');assert.equal(identity.device_information.firmware,'v1.2.3');
 assert.equal(cleanIdentity({info:{...info,firmware:{status:'ok',value:'private-serial'}}}).device_information.firmware,null);
 assert.equal(identifyFixture({info:{model:{status:'ok',value:'unknown model 123'}}}).status,'reported-unmapped');
 assert.equal(identifyFixture({info,advertisement:{productCodes:['400T5']}}).status,'conflict');
});

import {uartWriteBrightness,dimLevel,cleanControlTest} from '../diagnostics.js';
test('dim-only control write vector matches native Nanlite C layout and never increases light',()=>{
 assert.equal(dimLevel(50),25);assert.equal(dimLevel(1),null);assert.equal(dimLevel(0),null);assert.equal(dimLevel(101),null);
 const bytes=uartWriteBrightness(6,25);assert.deepEqual([...bytes.slice(0,13)],[250,85,0,17,1,6,4,1,1,0,25,0,4]);
 const sum=bytes.slice(0,13).reduce((a,b)=>a+b,1);assert.equal((bytes[13]<<8)|bytes[14],sum);
 assert.throws(()=>uartWriteBrightness(6,0));
});
test('firmware test capability/results parser distinguishes send and restoration and hides raw payload',()=>{
 assert.equal(parseFirmwareLine('TEST_CAP 1').type,'test-cap');
 assert.equal(parseFirmwareLine('TEST_SLOT 0 eligible=1 level=50 model=Ace 25c transport=sidus').value.eligible,true);
 const r=parseFirmwareLine('TEST_RESULT slot=0 status=sent original=50 reduced=25 restore=1').value;
 assert.deepEqual(r,{slot:0,status:'sent',original:50,reduced:25,restoreSent:true});
 const x=cleanControlTest({...r,raw:'secret',visual:'no'});assert.equal(x.visual,'no');assert.equal(x.restore_verified,false);assert.equal(x.raw,undefined);
 assert.equal(parseFirmwareLine('TEST_SLOT 50 eligible=1 level=50 model=Ace 25c transport=sidus'),null);
});

import {allowsUartProbe} from '../diagnostics.js';
test('UART probing requires opt-in without contradictory identity evidence',()=>{
 const declaredAtConnect={brand:'Nanlite 南光',model:'PavoTube II 6C'};
 assert.equal(allowsUartProbe({localName:declaredAtConnect.model}),false);
 assert.equal(allowsUartProbe({declaredAtConnect}),true);
 assert.equal(allowsUartProbe({declaredAtConnect,localName:'Nanlite PavoTube II 6C'}),true);
 for(const other of [
  {localName:'Godox ML100Bi'},
  {localName:'SLCK Light'},
  {advertisement:{sidusHint:true}},
  {info:{model:{status:'ok',value:'Unlisted device'}}},
  {info:{model:{status:'ok',value:'PavoTube II 30C'}}},
  {info:{manufacturer:{status:'ok',value:'amaran'}}},
  {localName:'PavoTube II 6C',advertisement:{productCodes:['400U5']}}
 ])assert.equal(allowsUartProbe({declaredAtConnect,...other}),false);
});

test('download redacts contact details and addresses adjacent to Chinese text',()=>{
 const notes='邮箱user@example.com电话13800000000地址192.168.1.1蓝牙AA:BB:CC:DD:EE:FF密钥'+'a'.repeat(32);
 const r=makeReport({notes,model:'user@example.com',firmwareLabel:'13800000000'});
 assert.equal(r.notes,'邮箱[email redacted]电话[phone redacted]地址[IP redacted]蓝牙[address redacted]密钥[hex redacted]');
 assert.equal(r.model_detail,'[email redacted]');
 assert.equal(r.firmware_label,'[phone redacted]');
});
