import { CATALOG, isKnownCatalogModel, modelEvidence } from './catalog.js?v=0.6.1';
export const WEB_VERSION = '0.6.1';
export const BASE_COMMIT = '3f10ce034d4bf0fa6e547b9a3f978fcaad364575';
export const SERVICES = [
  { id: '00001827-0000-1000-8000-00805f9b34fb', name: 'Mesh Provisioning', kind: 'mesh' },
  { id: '00001828-0000-1000-8000-00805f9b34fb', name: 'Mesh Proxy', kind: 'mesh' },
  { id: '0003cdd0-0000-1000-8000-00805f9b0131', name: 'USR IOT BLE UART', kind: 'uart' },
  { id: '0000fff0-0000-1000-8000-00805f9b34fb', name: 'Feasycom 候选服务', kind: 'feasy' },
  { id: '0000180a-0000-1000-8000-00805f9b34fb', name: 'Device Information', kind: 'info' },
  { id: '0000180f-0000-1000-8000-00805f9b34fb', name: 'Battery Service', kind: 'info' }
];
export const SERVICE_IDS = SERVICES.map(s => s.id);
export const COMMANDS = Object.freeze(['STATE','MESH STATUS','MESH SCAN ON','MESH SCAN LIST','MESH SCAN OFF','MESH TEST LIST']);
const numeric = (obj, keys) => Object.fromEntries(keys.filter(k => typeof obj?.[k] === 'number' && Number.isFinite(obj[k])).map(k=>[k,obj[k]]));
const TRANSPORTS = ['none','sidus','godox','nanlite-uart','nanlite-mesh','nanlite-mesh-full'];
const BEARERS = ['PB-ADV','PB-GATT','BLE-UART','GATT','UART','-'];
const BRANDS = ['amaran','sidus','godox','nanlite','unknown','conflict'];
function safeState(obj) {
  const out=numeric(obj,['t_ms','frames','flips','reads','timeouts','vsync','psram_kb','sram_kb']);
  if(TRANSPORTS.includes(obj?.transport)) out.transport=obj.transport;
  if(isKnownCatalogModel(obj?.model)) out.model=obj.model;
  if([0,1].includes(obj?.manual)) out.manual=!!obj.manual;
  else if(typeof obj?.manual==='boolean') out.manual=obj.manual;
  if(Number.isInteger(obj?.min_k)&&obj.min_k>=1000&&obj.min_k<=20000) out.min_k=obj.min_k;
  if(Number.isInteger(obj?.max_k)&&obj.max_k>=1000&&obj.max_k<=20000) out.max_k=obj.max_k;
  return out;
}
const clean = s => String(s ?? '').replace(/[\u0000-\u001f\u007f]/g,' ').slice(0,64);
export function classify(entries) {
  const found = new Set(entries.filter(x=>x.status==='found').map(x=>x.id.toLowerCase()));
  const uart = found.has(SERVICES[2].id), mesh = found.has(SERVICES[0].id)||found.has(SERVICES[1].id), feasy=found.has(SERVICES[3].id);
  if (uart && mesh) return {kind:'ambiguous',label:'UART + Mesh',evidence:'检测到两类服务；实际控制协议需验证。'};
  if (uart) return {kind:'uart',label:'BLE UART 候选',evidence:'发现 0003CDD0；尚未验证灯具读写。'};
  if (mesh && feasy) return {kind:'mesh-feasy',label:'Feasycom Mesh 候选',evidence:'发现 Mesh 和 FFF0；厂商与鉴权仍待验证。'};
  if (mesh) return {kind:'mesh',label:'BLE Mesh 候选',evidence:'发现 1827/1828；不代表品牌或控灯成功。'};
  if (feasy) return {kind:'unknown',label:'FFF0 候选',evidence:'FFF0 单独不足以确定 Feasycom Mesh。'};
  return {kind:'unknown',label:'协议未确认',evidence:'已授权服务中未得到协议证据。'};
}


// Exact public model code table from main/amaran_profile.c. Browser cannot
// validate the UUID MAC suffix as native firmware does: code is only a candidate.
export const SIDUS_PRODUCT_CODES = Object.freeze({
  "400U5": "Ace 25c",
  "400T5": "Ace 25x",
  "400X5": "Pano 120c",
  "400J5": "150c",
  "400K5": "300c",
  "40075": "COB 60x",
  "400M5": "COB 60x S",
  "400W5": "Pano 60c",
  "40145": "Ray 60c",
  "40165": "Ray 120c",
  "40185": "Ray 360c",
  "401A5": "Ray 660c",
  "400R5": "200c",
  "40035": "100x",
  "400O5": "100x S",
  "40055": "200x",
  "400Q5": "200x S",
  "40195": "300x",
  "40065": "COB 60d",
  "400L5": "COB 60d S",
  "40025": "100d",
  "400N5": "100d S",
  "40045": "200d",
  "400P5": "200d S",
  "40015": "P60c",
  "40005": "P60x",
  "400S5": "P40x",
  "400C5": "F21c",
  "400B5": "F21x",
  "400E5": "F22c",
  "400D5": "F22x",
  "40085": "T2c",
  "40095": "T4c",
  "400G5": "PT1c",
  "400H5": "PT2c",
  "400I5": "PT4c",
  "400F5": "SM5c",
  "400V5": "Go",
  "400Y5": "Verge",
  "400Z5": "Verge Max",
  "401B5": "Halo 60x",
  "401C5": "Halo 100x",
  "401D5": "Halo 200x",
  "401E5": "Halo 300x",
  "401F5": "Halo 600x"
});
export const INFO_FIELDS = Object.freeze([{key:'model',uuid:0x2a24},{key:'manufacturer',uuid:0x2a29},{key:'firmware',uuid:0x2a26}]);
const ID_BRANDS = ['Amaran 艾蒙拉','Godox 神牛','Nanlite 南光','NANLUX 南光专业影视'];
const normal = text => String(text??'').toLowerCase().replace(/[^a-z0-9]/g,'');
const modelsFor = brand => Object.values(CATALOG[brand]||{}).flat();
function brandHint(value) {
 const s=String(value??'').toLowerCase();
 if(/\bamaran\b|艾蒙拉/.test(s))return ID_BRANDS[0];
 if(/\bgodox\b|神牛/.test(s))return ID_BRANDS[1];
 if(/\bnanlux\b/.test(s))return ID_BRANDS[3];
 if(/\bnanlite\b|\bnanguang\b|南光/.test(s))return ID_BRANDS[2];
 return null;
}
function matchKnown(value, hint=null) {
 const text=String(value??'').trim();
 if(!text)return null;
 const explicit=brandHint(text);
 const simplified=text.replace(/^(amaran|godox|nanlite|nanlux|nanguang|aputure|艾蒙拉|神牛|南光)[\s_:-]*/i,'');
 const code=normal(simplified);
 if(!code)return null;
 if(SIDUS_PRODUCT_CODES[code.toUpperCase()] && (!hint||hint===ID_BRANDS[0]) && (!explicit||explicit===ID_BRANDS[0]))return {brand:ID_BRANDS[0],model:SIDUS_PRODUCT_CODES[code.toUpperCase()]};
 const choices=[];
 for(const brand of ID_BRANDS){
  if((hint&&brand!==hint)||(explicit&&brand!==explicit))continue;
  for(const model of modelsFor(brand))if(normal(model)===code)choices.push({brand,model});
 }
 return choices.length===1?choices[0]:null;
}
const genericName = v => !v||/^(?:slck(?: light)?|sidus(?: light)?|gd_led|godox|nanlite|nanlux|nanguang|unknown|light|ble light|device)$/i.test(String(v).trim());
export function decodeInfoValue(view){
 if(!view||!Number.isFinite(view.byteLength)||view.byteLength===0||view.byteLength>128)return null;
 const decoded=new TextDecoder('utf-8',{fatal:true}).decode(new Uint8Array(view.buffer,view.byteOffset,view.byteLength)).replace(/\0+$/,'').trim();
 if(!decoded||/[\u0000-\u001f\u007f]/.test(decoded))return null;
 return sanitizeText(decoded,64);
}
function bytes(view){return view&&Number.isFinite(view.byteLength)?new Uint8Array(view.buffer,view.byteOffset,view.byteLength):new Uint8Array();}
export function parseAdvertisement(event){
 // Only known public service UUIDs/types and nonunique product IDs are kept.
 // The provision UUID contains an actual MAC suffix; never keep or upload it.
 const known=new Set(), codes=new Set();let sidusHint=false,proxy=false;
 for(const uuid of event?.uuids||[]){const key=String(uuid).toLowerCase();if(SERVICE_IDS.includes(key))known.add(key);}
 for(const [uuid,view] of event?.serviceData||[]){
  const id=String(uuid).toLowerCase();if(!SERVICE_IDS.includes(id))continue;known.add(id);
  const b=bytes(view);
  if(id===SERVICES[0].id&&b.length>=16){
   const prefix=String.fromCharCode(...b.slice(0,12));
   if(/^[0-9A-Z]{5}-[0-9A-F]{6}$/.test(prefix)){sidusHint=true;const code=prefix.slice(0,5);if(SIDUS_PRODUCT_CODES[code])codes.add(code);}
  }
  if(id===SERVICES[1].id&&b.length===9&&b[0]===0)proxy=true;
 }
 for(const [company,view] of event?.manufacturerData||[]){
  const b=bytes(view);
  // Company bytes omitted by Web Bluetooth. Shape only; MAC can't be verified.
  if(company===0x0211&&b.length===27&&b[0]===0&&b[7]===0x02)sidusHint=true;
 }
 const named=matchKnown(event?.name);
 return {serviceIds:[...known],productCodes:[...codes],sidusHint,proxy,named:named?[named]:[]};
}
export function mergeAdvertisement(previous,next){
 const a=previous||{},n=next||{};
 const names=[...(a.named||[]),...(n.named||[])].filter((x,i,arr)=>arr.findIndex(y=>y.brand===x.brand&&y.model===x.model)===i);
 return {status:'observed',serviceIds:[...new Set([...(a.serviceIds||[]),...(n.serviceIds||[])])],productCodes:[...new Set([...(a.productCodes||[]),...(n.productCodes||[])])],sidusHint:!!(a.sidusHint||n.sidusHint),proxy:!!(a.proxy||n.proxy),named:names.slice(0,4)};
}
export function identifyFixture({info={},advertisement={},name=''}={}){
 const manufacturer=info.manufacturer?.value||'';
 const hint=brandHint(manufacturer);
 const reported=matchKnown(info.model?.value,hint);
 const reportedAny=matchKnown(info.model?.value);
 const named=matchKnown(name);
 const candidates=[];
 if(named)candidates.push({...named,source:'device-name'});
 for(const n of advertisement.named||[])if(ID_BRANDS.includes(n.brand)&&modelsFor(n.brand).includes(n.model))candidates.push({...n,source:'advertised-name'});
 for(const code of advertisement.productCodes||[])if(SIDUS_PRODUCT_CODES[code])candidates.push({brand:ID_BRANDS[0],model:SIDUS_PRODUCT_CODES[code],source:'sidus-product-code'});
 const unique=[...new Map(candidates.map(x=>[x.brand+'/'+x.model,x])).values()];
 const brandConflict=!!(hint&&reportedAny&&reportedAny.brand!==hint)||!!(hint&&unique.some(c=>c.brand!==hint));
 const conflict=brandConflict||(reported?unique.some(x=>x.brand!==reported.brand||x.model!==reported.model):unique.length>1);
 if(conflict)return {status:'conflict',brand:null,model:null,source:'conflict'};
 if(reported)return {...reported,status:'device-reported',source:'device-information'};
 if(info.model?.status==='ok'&&!genericName(info.model.value))return {status:'reported-unmapped',brand:hint,model:null,source:'device-information'};
 if(unique.length===1)return {...unique[0],status:'candidate'};
 if(hint)return {status:'brand-only',brand:hint,model:null,source:'manufacturer-info'};
 if(advertisement.sidusHint||/\bslck\b|\bsidus\b/i.test(name))return {status:'brand-only',brand:null,model:null,source:'sidus-hint'};
 return {status:'unknown',brand:null,model:null,source:'none'};
}
// The UART service is shared by unrelated devices. A declaration permits
// probing only when available device evidence does not contradict it.
export function allowsUartProbe(ble) {
 const declared=ble?.declaredAtConnect;
 if(declared?.brand!==ID_BRANDS[2]||declared.model!=='PavoTube II 6C')return false;
 const id=identifyFixture({info:ble.info,advertisement:ble.advertisement,name:ble.localName});
 if(id.status==='conflict'||id.status==='reported-unmapped'||id.source==='sidus-hint')return false;
 if(ble.advertisement?.sidusHint||id.brand&&id.brand!==declared.brand)return false;
 const nameBrand=brandHint(ble.localName);
 return (!nameBrand||nameBrand===declared.brand)&&(!id.model||id.model===declared.model);
}
function safeVersion(value){
 const v=String(value||'').trim();
 return /^[vV]?\d{1,4}(?:[._-]\d{1,6}){1,4}(?:[- ](?:beta|alpha|rc)\d{0,3})?$/i.test(v)?v:null;
}
export function cleanIdentity(ble={}){
 const info=ble.info||{}, ad=ble.advertisement||{};
 const identity=identifyFixture({info,advertisement:ad,name:ble.localName});
 // Never include raw device names, raw DIS values, MAC suffix, network ID or service data.
 const knownInfo=matchKnown(info.model?.value,brandHint(info.manufacturer?.value));
 return {status:identity.status,brand:identity.brand,model:identity.model,source:identity.source,
  device_information:{model_status:info.model?.status||'skipped',manufacturer_status:info.manufacturer?.status||'skipped',firmware_status:info.firmware?.status||'skipped',
    model:knownInfo?.model||null,manufacturer:brandHint(info.manufacturer?.value),firmware:safeVersion(info.firmware?.value)},
  advertisement:{status:['unsupported','observed','timeout','error','skipped'].includes(ad.status)?ad.status:'skipped',
    services:(ad.serviceIds||[]).filter(x=>SERVICE_IDS.includes(x)),sidus_product_codes:(ad.productCodes||[]).filter(x=>Object.hasOwn(SIDUS_PRODUCT_CODES,x)),
    sidus_hint:!!ad.sidusHint,mesh_proxy:!!ad.proxy}};
}

export function parseFirmwareLine(line) {
  let m;
  for (const [prefix, type, keys] of [
    ['STATE ','state',['t_ms','frames','flips','reads','timeouts','vsync','psram_kb','sram_kb']],
    ['MESH ','mesh',['bt','cfg','prov','local','scan','tx','tx_err','rx','paired']]
  ]) if (line.startsWith(prefix)) {
    try {
      const obj=JSON.parse(line.slice(prefix.length));
      if (!obj || typeof obj!=='object' || Array.isArray(obj)) return null;
      const value=type==='state'?safeState(obj):numeric(obj,keys);
      if(type==='mesh' && Array.isArray(obj.slots)) value.online=obj.slots.filter(x=>x?.on===1).length;
      return {type,value};
    } catch {return {type:'invalid',value:type};}
  }
  if ((m=line.match(/^TEST_CAP 1$/))) return {type:'test-cap',value:true};
  if ((m=line.match(/^TEST_SLOT (\d+) eligible=([01]) level=(\d+) model=(.*?) transport=(\S+)$/))) {
    const index=Number(m[1]),level=Number(m[3]);
    if(index>=10||level>100||!TRANSPORTS.includes(m[5]))return null;
    return {type:'test-slot',value:{index,eligible:m[2]==='1',level,model:isKnownCatalogModel(m[4])?m[4]:null,transport:m[5]}};
  }
  if(line==='TEST_LIST_END')return {type:'test-list-end',value:true};
  if ((m=line.match(/^TEST_RESULT slot=(\d+) status=(sent|not_eligible|send_failed|restore_failed|state_changed) original=(\d+) reduced=(\d+) restore=([01])$/))) {
    const slot=Number(m[1]),original=Number(m[3]),reduced=Number(m[4]);
    if(slot>=10||original>100||reduced>100)return null;
    return {type:'test-result',value:{slot,status:m[2],original,reduced,restoreSent:m[5]==='1'}};
  }
  if ((m=line.match(/^SCAN_COUNT\s+(\d+)\s*$/))) return {type:'count',value:Number(m[1])};
  if ((m=line.match(/^SCAN_DEV\s+(\d+)\s/))) {
    const brand=(line.match(/\bbrand=(amaran|sidus|godox|nanlite|unknown|conflict)(?=\s|$)/i)||[])[1]?.toLowerCase()||'unknown';
    const rssi=Number((line.match(/\brssi=(-?\d+)(?=\s|$)/)||[])[1]);
    const bearer=(line.match(/\bbearer=([\w-]+)(?=\s|$)/)||[])[1]||'-';
    const model=(line.match(/\bmodel=(.*?)\s+manual=/)||[])[1]||'-';
    const pairable=(line.match(/\bpairable=([01])(?=\s|$)/)||[])[1];
    const manual=(line.match(/\bmanual=([01])(?=\s|$)/)||[])[1];
    const net=(line.match(/\bnet=(same|other|-)(?=\s|$)/)||[])[1];
    const restore=(line.match(/\brestore=([01])(?=\s|$)/)||[])[1];
    const ver=line.match(/\bver=(\d+)-(\d+):(\d+)(?=\s|$)/);
    return {type:'device',value:{index:Number(m[1]),brand,model:clean(model),rssi:Number.isFinite(rssi)?rssi:null,bearer:BEARERS.includes(bearer)?bearer:'-',pairable:pairable===undefined?null:pairable==='1',manual:manual===undefined?null:manual==='1',network:net||null,restore:restore===undefined?null:restore==='1',live_profile:ver&&Number(ver[1])>=1000&&Number(ver[2])<=20000&&Number(ver[2])>=Number(ver[1])&&Number(ver[3])<=2?{min_k:Number(ver[1]),max_k:Number(ver[2]),kind:Number(ver[3])}:null}};
  }
  if ((m=line.match(/^OK:MESH_SCAN=([01])\s*$/))) return {type:'scan',value:m[1]==='1'};
  if (/^ERR:/.test(line)) return {type:'error',value:'固件返回错误（原始内容不导出）'};
  return null;
}
export function sanitizeText(text,max=500){
 return String(text??'').replace(/[\x00-\x1f\x7f]/g,' ')
  .replace(/(?<![0-9a-f])(?:[0-9a-f]{2}[:-]){5}[0-9a-f]{2}(?![0-9a-f])/gi,'[address redacted]')
  .replace(/[0-9a-f]{32,}/gi,'[hex redacted]')
  .replace(/\b[\w.+-]+@[\w.-]+\.[a-z]{2,}\b/gi,'[email redacted]')
  .replace(/(?<!\d)(?:\d{1,3}\.){3}\d{1,3}(?!\d)/g,'[IP redacted]')
  .replace(/(?<!\d)1[3-9]\d{9}(?!\d)/g,'[phone redacted]').slice(0,max);
}
export function makeReport({ble, firmware, brand='',series='',fixtureModel='',model='',notes='',firmwareLabel='',environment={},date=new Date()}) {
  // Allow-list all fields: never include device IDs, names, raw logs, keys, node addresses,
  // arbitrary GATT read values or serial lines.
  const mapped=(ble?.services||[]).filter(s=>SERVICE_IDS.includes(s.id)).map(s=>({
    id:s.id,status:['found','unavailable','timeout'].includes(s.status)?s.status:'unavailable',
    elapsed_ms:Number.isFinite(s.elapsedMs)?Math.round(s.elapsedMs):null,characteristics:(s.characteristics||[]).map(c=>({uuid:String(c.uuid).toLowerCase(),read:!!c.read,write:!!c.write,notify:!!c.notify})).filter(c=>/^[0-9a-f-]{36}$/.test(c.uuid))
  }));
  return {schema:3,diagnostic_mode:'deep',web_version:WEB_VERSION,source_base_commit:BASE_COMMIT,created_at:date.toISOString(),
    environment:{secure:!!environment.secure,web_bluetooth:!!environment.bluetooth,web_serial:!!environment.serial},
    declared_model_evidence:modelEvidence(brand,fixtureModel).status,declared_brand:sanitizeText(brand,64),declared_series:sanitizeText(series,64),declared_model:sanitizeText(fixtureModel||model,64),model_detail:sanitizeText(model,64),notes:sanitizeText(notes),firmware_label:sanitizeText(firmwareLabel,64),
    browser_ble:{declared_at_connect:ble?.declaredAtConnect&&Object.hasOwn(CATALOG,ble.declaredAtConnect.brand)?{brand:ble.declaredAtConnect.brand,model:isKnownCatalogModel(ble.declaredAtConnect.model)?ble.declaredAtConnect.model:null}:null,selected:!!ble?.selected,connected:!!ble?.connected,ever_connected:!!ble?.everConnected,connect_ms:Number.isFinite(ble?.connectMs)?Math.round(ble.connectMs):null,services:mapped,protocol:classify(mapped).kind,identity:cleanIdentity(ble),control_test:cleanControlTest(ble?.controlTest),probe_results:cleanProbes(ble?.probes),error:ble?.error?sanitizeText(ble.error,64):null},
    firmware_serial:{control_test:cleanControlTest(firmware?.controlTest),opened:!!firmware?.opened,ever_opened:!!firmware?.everOpened,mesh:firmware?.mesh?numeric(firmware.mesh,['bt','cfg','prov','local','scan','tx','tx_err','rx','paired','online']):null,state:firmware?.state?safeState(firmware.state):null,scan_count:Number.isFinite(firmware?.count)?firmware.count:null,events:cleanFirmwareEvents(firmware?.events),scan_devices:(firmware?.devices||[]).map(d=>({index:d.index,brand:BRANDS.includes(d.brand)?d.brand:'unknown',model:isKnownCatalogModel(d.model)?d.model:null,bearer:BEARERS.includes(d.bearer)?d.bearer:'-',rssi:Number.isFinite(d.rssi)?d.rssi:null,pairable:typeof d.pairable==='boolean'?d.pairable:null,manual:typeof d.manual==='boolean'?d.manual:null,network:['same','other','-'].includes(d.network)?d.network:null,restore:typeof d.restore==='boolean'?d.restore:null,live_profile:d.live_profile&&Number.isInteger(d.live_profile.min_k)&&Number.isInteger(d.live_profile.max_k)&&d.live_profile.min_k>=1000&&d.live_profile.max_k<=20000&&d.live_profile.max_k>=d.live_profile.min_k&&[0,1,2].includes(d.live_profile.kind)?{min_k:d.live_profile.min_k,max_k:d.live_profile.max_k,kind:d.live_profile.kind}:null}))},
    limitations:['Browser GATT connection is not proof of firmware or proprietary control.','Firmware discovery does not prove pairing or command success.','No raw logs, Bluetooth device names or addresses exported automatically.']
  };
}

// Strict read-only Nanlite UART query (group 01 brightness, 8-byte payload).
// Matches the public vmedea protocol and current C nanlite_uart_read_param layout.
export function uartReadBrightness(seq) {
  const frame=Uint8Array.from([0xfa,0x55,0,17,1,seq&255,1,1,1,0,0,0,0,0,0,13,10]);
  const checksum=(frame.slice(0,13).reduce((a,b)=>a+b,1))&65535;
  frame[13]=checksum>>8;frame[14]=checksum&255;return frame;
}
// Exact native NANLITE_OPT_BRIGHTNESS write, only called by explicit dim/restore UI.
export function uartWriteBrightness(seq,pct){
 if(!Number.isInteger(pct)||pct<1||pct>100)throw Error('invalid level');
 const frame=Uint8Array.from([0xfa,0x55,0,17,1,seq&255,4,1,1,0,pct,0,4,0,0,13,10]);
 const checksum=(frame.slice(0,13).reduce((a,b)=>a+b,1))&65535;
 frame[13]=checksum>>8;frame[14]=checksum&255;return frame;
}
export function dimLevel(original){return Number.isInteger(original)&&original>=2&&original<=100?Math.floor(original/2):null}
export function cleanControlTest(t){
 if(!t)return null;
 const out={status:['sent','not_eligible','send_failed','restore_failed','state_changed','verified','unconfirmed','timeout'].includes(t.status)?t.status:'unconfirmed',
 original:Number.isInteger(t.original)&&t.original>=0&&t.original<=100?t.original:null,
 reduced:Number.isInteger(t.reduced)&&t.reduced>=0&&t.reduced<=100?t.reduced:null,
 restore_sent:!!t.restoreSent,restore_verified:!!t.restoreVerified,dim_verified:!!t.dimVerified,
 visual:['yes','no'].includes(t.visual)?t.visual:null};
 if(Number.isInteger(t.slot)&&t.slot>=0&&t.slot<10)out.slot=t.slot;
 return out;
}
export const hex = bytes=>Array.from(bytes,b=>b.toString(16).padStart(2,'0')).join('');
export function validateBrightnessResponse(bytes,seq){
  const b=Uint8Array.from(bytes);
  if(b.length!==17||b[0]!==0xfa||b[1]!==0x55||b[2]!==0||b[3]!==17||b[4]!==1||b[5]!==seq||b[6]!==2||b[7]!==1||b[8]!==1||b[15]!==13||b[16]!==10)return null;
  if(((b.slice(0,13).reduce((a,v)=>a+v,1))&65535)!==((b[13]<<8)|b[14]))return null;
  const value=(b[9]<<8)|b[10];if(value>100)return null;
  // Channel/unknown fields omitted from export, only safe brightness value plus sequence.
  return {brightness_pct:value,sequence:seq};
}
export function cleanProbes(probes=[]){return (probes||[]).filter(p=>['battery','uart_brightness','uart_feedback'].includes(p.kind)).slice(0,12).map(p=>{
  const r={kind:p.kind,status:['ok','unavailable','timeout','error','skipped'].includes(p.status)?p.status:'error',elapsed_ms:Number.isFinite(p.elapsedMs)?Math.round(p.elapsedMs):null};
  if(p.kind==='battery'&&Number.isInteger(p.value)&&p.value>=0&&p.value<=100)r.battery_percent=p.value;
  if(p.kind==='uart_brightness'&&Number.isInteger(p.sequence)&&p.sequence>=0&&p.sequence<=255){r.sequence=p.sequence;r.tx_dispatched=!!p.sent;if(p.sent)r.tx_hex=hex(uartReadBrightness(p.sequence));if(Number.isInteger(p.brightness)&&p.brightness>=0&&p.brightness<=100)r.brightness_percent=p.brightness}
  if(p.kind==='uart_feedback')r.notification_count=Math.max(0,Math.min(500,Number(p.count)||0));
  return r;
})}
export function cleanFirmwareEvents(events=[]){return (events||[]).filter(e=>COMMANDS.includes(e.command)&&['sent','error','ok','timeout'].includes(e.status)).slice(-30).map(e=>({command:e.command,status:e.status,at_ms:Number.isFinite(e.atMs)?Math.round(e.atMs):null}))}
