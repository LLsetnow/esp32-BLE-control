import { CATALOG, isKnownCatalogModel, modelEvidence } from './catalog.js?v=0.3.0';
export const WEB_VERSION = '0.3.0';
export const BASE_COMMIT = '74f0b73364935a7013425aa1ff028c6d7789ff1b';
export const SERVICES = [
  { id: '00001827-0000-1000-8000-00805f9b34fb', name: 'Mesh Provisioning', kind: 'mesh' },
  { id: '00001828-0000-1000-8000-00805f9b34fb', name: 'Mesh Proxy', kind: 'mesh' },
  { id: '0003cdd0-0000-1000-8000-00805f9b0131', name: 'USR IOT BLE UART', kind: 'uart' },
  { id: '0000fff0-0000-1000-8000-00805f9b34fb', name: 'Feasycom 候选服务', kind: 'feasy' },
  { id: '0000180a-0000-1000-8000-00805f9b34fb', name: 'Device Information', kind: 'info' },
  { id: '0000180f-0000-1000-8000-00805f9b34fb', name: 'Battery Service', kind: 'info' }
];
export const SERVICE_IDS = SERVICES.map(s => s.id);
export const COMMANDS = Object.freeze(['STATE','MESH STATUS','MESH SCAN ON','MESH SCAN LIST','MESH SCAN OFF']);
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
 return String(text??'').replace(/\b(?:[0-9a-f]{2}[:-]){5}[0-9a-f]{2}\b/gi,'[address redacted]').replace(/\b[0-9a-f]{32,}\b/gi,'[hex redacted]').replace(/[\r\n\t]+/g,' ').slice(0,max);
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
    browser_ble:{declared_at_connect:ble?.declaredAtConnect&&Object.hasOwn(CATALOG,ble.declaredAtConnect.brand)?{brand:ble.declaredAtConnect.brand,model:isKnownCatalogModel(ble.declaredAtConnect.model)?ble.declaredAtConnect.model:null}:null,selected:!!ble?.selected,connected:!!ble?.connected,ever_connected:!!ble?.everConnected,connect_ms:Number.isFinite(ble?.connectMs)?Math.round(ble.connectMs):null,services:mapped,protocol:classify(mapped).kind,probe_results:cleanProbes(ble?.probes),error:ble?.error?sanitizeText(ble.error,64):null},
    firmware_serial:{opened:!!firmware?.opened,ever_opened:!!firmware?.everOpened,mesh:firmware?.mesh?numeric(firmware.mesh,['bt','cfg','prov','local','scan','tx','tx_err','rx','paired','online']):null,state:firmware?.state?safeState(firmware.state):null,scan_count:Number.isFinite(firmware?.count)?firmware.count:null,events:cleanFirmwareEvents(firmware?.events),scan_devices:(firmware?.devices||[]).map(d=>({index:d.index,brand:BRANDS.includes(d.brand)?d.brand:'unknown',model:isKnownCatalogModel(d.model)?d.model:null,bearer:BEARERS.includes(d.bearer)?d.bearer:'-',rssi:Number.isFinite(d.rssi)?d.rssi:null,pairable:typeof d.pairable==='boolean'?d.pairable:null,manual:typeof d.manual==='boolean'?d.manual:null,network:['same','other','-'].includes(d.network)?d.network:null,restore:typeof d.restore==='boolean'?d.restore:null,live_profile:d.live_profile&&Number.isInteger(d.live_profile.min_k)&&Number.isInteger(d.live_profile.max_k)&&d.live_profile.min_k>=1000&&d.live_profile.max_k<=20000&&d.live_profile.max_k>=d.live_profile.min_k&&[0,1,2].includes(d.live_profile.kind)?{min_k:d.live_profile.min_k,max_k:d.live_profile.max_k,kind:d.live_profile.kind}:null}))},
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
