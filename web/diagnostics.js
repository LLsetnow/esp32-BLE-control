export const WEB_VERSION = '0.1.0';
export const BASE_COMMIT = 'ffbe3572e9b1132ea8d0776e26ded6c283d1c80b';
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
      const value=numeric(obj,keys);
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
    return {type:'device',value:{index:Number(m[1]),brand,model:clean(model),rssi:Number.isFinite(rssi)?rssi:null,bearer:clean(bearer),pairable:pairable===undefined?null:pairable==='1'}};
  }
  if ((m=line.match(/^OK:MESH_SCAN=([01])\s*$/))) return {type:'scan',value:m[1]==='1'};
  if (/^ERR:/.test(line)) return {type:'error',value:'固件返回错误（原始内容不导出）'};
  return null;
}
export function sanitizeText(text,max=500){
 return String(text??'').replace(/\b(?:[0-9a-f]{2}[:-]){5}[0-9a-f]{2}\b/gi,'[address redacted]').replace(/\b[0-9a-f]{32,}\b/gi,'[hex redacted]').replace(/[\r\n\t]+/g,' ').slice(0,max);
}
export function makeReport({ble, firmware, model='',notes='',firmwareLabel='',environment={},date=new Date()}) {
  // Allow-list all fields: never include device IDs, names, raw logs, keys, node addresses,
  // arbitrary GATT read values or serial lines.
  const mapped=(ble?.services||[]).filter(s=>SERVICE_IDS.includes(s.id)).map(s=>({
    id:s.id,status:['found','unavailable','timeout'].includes(s.status)?s.status:'unavailable',
    characteristics:(s.characteristics||[]).map(c=>({uuid:String(c.uuid).toLowerCase(),read:!!c.read,write:!!c.write,notify:!!c.notify})).filter(c=>/^[0-9a-f-]{36}$/.test(c.uuid))
  }));
  return {schema:1,web_version:WEB_VERSION,source_base_commit:BASE_COMMIT,created_at:date.toISOString(),
    environment:{secure:!!environment.secure,web_bluetooth:!!environment.bluetooth,web_serial:!!environment.serial},
    declared_model:sanitizeText(model,64),notes:sanitizeText(notes),firmware_label:sanitizeText(firmwareLabel,64),
    browser_ble:{selected:!!ble?.selected,connected:!!ble?.connected,ever_connected:!!ble?.everConnected,connect_ms:Number.isFinite(ble?.connectMs)?Math.round(ble.connectMs):null,services:mapped,protocol:classify(mapped).kind,error:ble?.error?sanitizeText(ble.error,64):null},
    firmware_serial:{opened:!!firmware?.opened,ever_opened:!!firmware?.everOpened,mesh:firmware?.mesh?numeric(firmware.mesh,['bt','cfg','prov','local','scan','tx','tx_err','rx','paired','online']):null,state:firmware?.state?numeric(firmware.state,['t_ms','frames','flips','reads','timeouts','vsync','psram_kb','sram_kb']):null,scan_count:Number.isFinite(firmware?.count)?firmware.count:null,scan_devices:(firmware?.devices||[]).map(d=>({index:d.index,brand:['amaran','sidus','godox','nanlite','unknown','conflict'].includes(d.brand)?d.brand:'unknown',bearer:['PB-ADV','PB-GATT','GATT','UART','-'].includes(d.bearer)?d.bearer:'-',rssi:Number.isFinite(d.rssi)?d.rssi:null,pairable:typeof d.pairable==='boolean'?d.pairable:null}))},
    limitations:['Browser GATT connection is not proof of firmware or proprietary control.','Firmware discovery does not prove pairing or command success.','No raw logs, fixture names or identifiers exported automatically.']
  };
}
