import {WEB_VERSION,BASE_COMMIT,SERVICES,SERVICE_IDS,COMMANDS,classify,parseFirmwareLine,makeReport,uartReadBrightness,uartWriteBrightness,dimLevel,validateBrightnessResponse,allowsUartProbe,INFO_FIELDS,decodeInfoValue,parseAdvertisement,mergeAdvertisement,identifyFixture} from './diagnostics.js?v=0.6.1';
import {CATALOG,modelEvidence} from './catalog.js?v=0.6.1';
const $=id=>document.getElementById(id);
function fillSelect(el,options,placeholder){el.replaceChildren();el.add(new Option(placeholder,''));for(const v of options)el.add(new Option(v,v));el.disabled=!options.length}
function updateModelEvidence(){text('modelEvidence',modelEvidence($('brand').value,$('fixtureModel').value).label);renderIdentity()}
function initCatalog(){fillSelect($('brand'),Object.keys(CATALOG),'请选择厂商');$('brand').addEventListener('change',()=>{const series=Object.keys(CATALOG[$('brand').value]||{});fillSelect($('series'),[...series,'其他 / 未知'],'请选择系列');fillSelect($('fixtureModel'),[],'请先选择系列');updateModelEvidence()});$('series').addEventListener('change',()=>{const models=CATALOG[$('brand').value]?.[$('series').value]||[];fillSelect($('fixtureModel'),[...models,'其他 / 未知'],'请选择型号');updateModelEvidence()});$('fixtureModel').addEventListener('change',updateModelEvidence);updateModelEvidence()}
const ui={mode:'ble',bleBusy:false,serialBusy:false,serialScan:false,uploadBusy:false,pulseBusy:false};
let ble={},fw={},device=null,server=null,port=null,reader=null,writer=null,readTask=null,serialBuffer='',serialClosing=false,scanGeneration=0;
const environment={secure:window.isSecureContext,bluetooth:!!navigator.bluetooth,serial:!!navigator.serial};
const now=()=>new Date().toLocaleTimeString('zh-CN',{hour12:false});
const sleep=ms=>new Promise(r=>setTimeout(r,ms));
const text=(id,val)=>{$(id).textContent=String(val??'—')};
const errorKind=err=>['NotFoundError','NotAllowedError','NetworkError','SecurityError','InvalidStateError','NotSupportedError','AbortError','TimeoutError','OperationError'].includes(err?.name)?err.name:'Error';
function timed(p,ms){let t;return Promise.race([p,new Promise((_,reject)=>{t=setTimeout(()=>{const e=new Error('timeout');e.name='TimeoutError';reject(e)},ms)})]).finally(()=>clearTimeout(t))}
function pill(id,label,type=''){const el=$(id);el.textContent=label;el.className='pill'+(type?' '+type:'')}
function log(msg,failed=false){const li=document.createElement('li');if(failed)li.className='failure';const time=document.createElement('time');time.textContent=now();const span=document.createElement('span');span.textContent=msg;li.append(time,span);$('log').prepend(li);while($('log').children.length>60)$('log').lastElementChild.remove()}
function step(id,state){$(id).className=state}
function capabilities(){const e=$('browserNotice');const available=[];if(environment.bluetooth)available.push('Web Bluetooth');if(environment.serial)available.push('Web Serial');if(!environment.secure){e.textContent='当前页面不是安全上下文。请通过 HTTPS 或 localhost 打开。';return}e.textContent=available.length?'浏览器能力：'+available.join(' / ')+' 可用；实际访问仍需选择设备授权。':'当前浏览器不支持 Web Bluetooth / Web Serial，请用桌面 Chrome 或 Edge 打开。';if(available.length)e.classList.add('good');if(!environment.bluetooth)e.textContent+=' 网页直连不可用：请使用支持 Web Bluetooth 的桌面 Chrome / Edge。'}
function canBlePulse(){
 return !!(device&&server?.connected&&ble.connected&&allowsUartProbe(ble)&&ble.probes?.some(p=>p.kind==='uart_brightness'&&p.status==='ok'&&dimLevel(p.brightness)!==null));
}
function buttons(){$('choose').disabled=ui.pulseBusy||!environment.secure||!environment.bluetooth||ui.bleBusy||!!ble.connected;$('disconnect').disabled=!device||ui.pulseBusy;$('serialConnect').disabled=ui.pulseBusy||!environment.secure||!environment.serial||ui.serialBusy||!!port;$('serialDisconnect').disabled=!port||serialClosing||ui.pulseBusy;document.querySelectorAll('.serial-action').forEach(b=>b.disabled=!fw.opened||ui.serialBusy||ui.serialScan||ui.pulseBusy);$('clear').disabled=!!device||!!port||ui.bleBusy||ui.serialBusy||ui.uploadBusy||ui.pulseBusy;$('upload').disabled=ui.pulseBusy||ui.uploadBusy||ui.bleBusy||ui.serialBusy||ui.serialScan||!$('uploadConsent').checked;$('blePulse').disabled=ui.pulseBusy||ui.bleBusy||!canBlePulse();$('serialPulse').disabled=ui.pulseBusy||ui.serialBusy||ui.serialScan||!fw.opened||!fw.testCap||!fw.testSlots?.some(s=>s.eligible&&String(s.index)===$('pulseSlot').value);$('pulseSlot').disabled=!fw.opened||!fw.testCap||ui.pulseBusy||ui.serialBusy||ui.serialScan;text('blePulseHint',canBlePulse()?'已验证 UART 亮度回读，可主动测试当前点亮的灯具。':'仅明确声明 PavoTube II 6C 且实测 UART 亮度回读成功时开放；Mesh 灯具请使用已配对的 ESP32。')}
function mode(m){ui.mode=m;for(const [key,el] of [['ble','bleTab'],['serial','serialTab']]){$(el).classList.toggle('active',key===m);$(el).setAttribute('aria-pressed',key===m?'true':'false');$(key+'Panel').hidden=key!==m}}
function cell(row,str,cls){const td=document.createElement('td');td.textContent=str;if(cls)td.className=cls;row.append(td);return td}
function emptyBody(id,cols,msg){const tr=document.createElement('tr');const td=cell(tr,msg,'empty');td.colSpan=cols;$(id).replaceChildren(tr)}
function showServices(){const rows=ble.services||[];if(!rows.length){emptyBody('servicesBody',3,'连接设备后自动检测已授权服务。');return}
 const body=$('servicesBody');body.replaceChildren();for(const s of rows){const row=document.createElement('tr');const td=cell(row,SERVICES.find(x=>x.id===s.id)?.name||s.id);const code=document.createElement('code');code.textContent=s.id;td.append(code);
 cell(row,s.status==='found'?'可见':s.status==='timeout'?'读取超时':'未取得',s.status==='found'?'good-text':'muted');const c=cell(row,'');for(const x of s.characteristics||[]){const code=document.createElement('code');code.textContent=x.uuid+' ['+[x.read?'R':'',x.write?'W':'',x.notify?'N':''].filter(Boolean).join('/')+']';c.append(code)}if(!c.children.length)c.textContent='—';body.append(row)}
 const p=classify(rows);pill('bleProtocol',p.label,p.kind==='unknown'?'warn':'green');text('protocolResult',p.label);text('protocolEvidence',p.evidence);text('serviceCount',rows.filter(x=>x.status==='found').length)
}
const identitySources={'device-information':'DIS 设备信息特征','device-name':'设备名称','advertised-name':'蓝牙广播名称','sidus-product-code':'Sidus Mesh Provisioning 产品码（无法校验 MAC）','manufacturer-info':'厂商名称特征','sidus-hint':'SLCK / Sidus 广播线索','conflict':'多个识别证据不一致','none':'无可用型号证据'};
function renderIdentity(){
 const selected=$('fixtureModel').value;const selectedBrand=$('brand').value;
 text('declaredResult',selected?selectedBrand+' / '+selected:'未选择型号');
 const actual=identifyFixture({info:ble.info,advertisement:ble.advertisement,name:ble.localName});
 let label='未确认';
 if(actual.status==='device-reported')label=actual.brand+' / '+actual.model+'（设备自报）';
 else if(actual.status==='candidate')label=actual.brand+' / '+actual.model+'（广播候选）';
 else if(actual.status==='reported-unmapped')label='设备自报型号未收录';
 else if(actual.status==='brand-only')label=(actual.brand||'Sidus 生态候选')+' / 型号未确认';
 else if(actual.status==='conflict')label='识别证据冲突 / 待核实';
 text('actualModel',label);
 const compare=actual.model&&selected&&selected!=='其他 / 未知'?(actual.model===selected?'；与用户选择一致':'；与用户选择不同，请核对'):'';
 text('identityEvidence',(identitySources[actual.source]||'未检测')+compare+(actual.status==='candidate'?'；需实际固件验证':''));
 for(const [key,id] of [['model','infoModel'],['manufacturer','infoManufacturer'],['firmware','infoFirmware']]){
  const item=ble.info?.[key];text(id,item?.status==='ok'?item.value:item?.status==='timeout'?'读取超时':item?.status==='unavailable'?'未提供 / 无法读取':'—');
 }
 const ad=ble.advertisement||{};const adText={unsupported:'浏览器未提供广播监听接口',timeout:'没有收到可读取的广播',error:'广播监听不可用',observed:'已捕获设备广播',skipped:'未检测'}[ad.status]||'未检测';
 const details=[ad.sidusHint?'Sidus 格式线索':null,ad.productCodes?.length?'产品码 '+ad.productCodes.join(' / '):null,ad.proxy?'Mesh Proxy 广播':null,ad.serviceIds?.length?'已知服务 '+ad.serviceIds.length:null].filter(Boolean);
 text('advertisementResult',adText+(details.length?'；'+details.join('；'):''));
}
async function watchSelectedAdvertisement(picked){
 if(typeof picked.watchAdvertisements!=='function'){ble.advertisement={status:'unsupported'};renderIdentity();return}
 const controller=new AbortController();let observed=false;
 const listener=event=>{if(device!==picked)return;observed=true;ble.advertisement=mergeAdvertisement(ble.advertisement,parseAdvertisement(event));renderIdentity()};
 picked.addEventListener('advertisementreceived',listener);
 try{
  await timed(picked.watchAdvertisements({signal:controller.signal}),1400);
  await sleep(1800);
  if(!observed&&device===picked)ble.advertisement={status:'timeout'};
 }catch(e){if(!observed&&device===picked)ble.advertisement={status:e?.name==='TimeoutError'?'timeout':'error'}}
 finally{controller.abort();picked.removeEventListener('advertisementreceived',listener);if(device===picked)renderIdentity()}
}
async function readDeviceInformation(picked,service){
 for(const f of INFO_FIELDS){
  if(device!==picked||!server?.connected)break;
  if(!service){ble.info[f.key]={status:'unavailable'};continue}
  try{
   const c=await timed(service.getCharacteristic(f.uuid),1800);if(!c.properties.read)throw Error('not readable');
   const value=decodeInfoValue(await timed(c.readValue(),1800));if(!value)throw Error('empty or invalid string');
   if(device!==picked)return;ble.info[f.key]={status:'ok',value};
  }catch(e){if(device!==picked)return;ble.info[f.key]={status:e?.name==='TimeoutError'?'timeout':'unavailable'}}
  renderIdentity();
 }
 if(device===picked)renderIdentity();
}
function setPulseResult(mode,result){
 const t=mode==='ble'?ble:fw;t.controlTest=result;
 const box=$(mode==='ble'?'blePulseResult':'serialPulseResult');box.hidden=false;
 const labels={sent:'亮度变化与恢复命令已被固件接受，请目视确认。',verified:'UART 降亮度与恢复回读均验证成功，请目视确认。',unconfirmed:'命令已尝试；回包未完全确认，请目视检查并恢复。',send_failed:'降亮度发送失败或未确认；已尝试恢复。',restore_failed:'恢复未确认，请用灯具原控制器恢复原亮度。',state_changed:'测试期间灯具状态或绑定变化，未覆盖新的状态；请检查。',not_eligible:'此灯位当前不符合测试条件。',timeout:'未得到固件回执，请检查灯具和恢复情况。'};
 box.textContent=(labels[result.status]||'结果未确认')+(result.original!=null&&result.reduced!=null?' 原亮度 '+result.original+'% → '+result.reduced+'%。':'');
 $(mode==='ble'?'bleVisual':'serialVisual').hidden=!['sent','verified','unconfirmed','send_failed','restore_failed','timeout','state_changed'].includes(result.status);
}
function visualResult(mode,seen){const t=mode==='ble'?ble:fw;if(!t.controlTest)return;t.controlTest.visual=seen?'yes':'no';const box=$(mode==='ble'?'blePulseResult':'serialPulseResult');box.textContent+=' 目视：'+(seen?'看到变化。':'未看到变化。');$(mode==='ble'?'bleVisual':'serialVisual').hidden=true;log('控灯测试目视反馈已记录')}
function clearBle(){ble={selected:false,connected:false,everConnected:false,services:[],probes:[],info:{},advertisement:{status:'skipped'}};$('blePulseResult').hidden=true;$('bleVisual').hidden=true;text('deepResult','深度诊断已开启：请选择你有权测试的灯具。');text('deviceName','—');text('latency','—');text('serviceCount','—');text('protocolResult','未检测');text('protocolEvidence','来自实际 GATT 服务');pill('bleProtocol','待识别');['stepSelect','stepConnect','stepDiscover'].forEach(id=>step(id,''));pill('bleStatus','未连接');showServices();renderIdentity()}
function onBleDisconnected(){ble.connected=false;server=null;pill('bleStatus','已断开','warn');log('GATT 连接已断开');buttons()}
async function closeBle(){const old=device;device=null;server=null;ble.connected=false;if(old){old.removeEventListener('gattserverdisconnected',onBleDisconnected);if(old.gatt?.connected)old.gatt.disconnect()}pill('bleStatus','已断开','warn');log('已断开网页蓝牙连接');buttons()}
async function chooseBle(){
 if(ui.bleBusy||ble.connected)return;
 // requestDevice must run in the direct click activation, before any awaited work.
 if(device){device.removeEventListener('gattserverdisconnected',onBleDisconnected);try{if(device.gatt?.connected)device.gatt.disconnect()}catch{}device=null;server=null}
 const declared={brand:$('brand').value,model:$('fixtureModel').value};
 clearBle();ui.bleBusy=true;buttons();step('stepSelect','pending');pill('bleStatus','等待选择','warn');
 try{
  const options=$('filter').value==='all'?{acceptAllDevices:true,optionalServices:SERVICE_IDS,optionalManufacturerData:[0x0211,0x1111]}:{filters:SERVICES.filter(x=>x.kind!=='info').map(x=>({services:[x.id]})),optionalServices:SERVICE_IDS,optionalManufacturerData:[0x0211,0x1111]};
  const picked=await navigator.bluetooth.requestDevice(options);
  device=picked;ble.selected=true;ble.declaredAtConnect=declared;ble.localName=picked.name||'';text('deviceName',picked.name||'未广播名称');renderIdentity();step('stepSelect','done');step('stepConnect','pending');pill('bleStatus','正在连接','warn');log('设备已由本地用户授权选择');
  picked.addEventListener('gattserverdisconnected',onBleDisconnected);
  await watchSelectedAdvertisement(picked);if(device!==picked)return;
  if(!picked.gatt)throw Object.assign(new Error('gatt unavailable'),{name:'NotSupportedError'});
  const start=performance.now();
  const connection=picked.gatt.connect();
  let abandoned=false;connection.then(s=>{if(abandoned||device!==picked){try{s.disconnect()}catch{}}}).catch(()=>{});
  try{server=await timed(connection,12000)}catch(e){abandoned=true;throw e}
  if(device!==picked){server.disconnect();return}
  ble.connected=true;ble.everConnected=true;ble.connectMs=performance.now()-start;text('latency',Math.round(ble.connectMs)+' ms');step('stepConnect','done');step('stepDiscover','pending');pill('bleStatus','已连接，读取服务','green');log('GATT 连接建立成功');
  const discovered=new Map();
  for(const s of SERVICES){if(device!==picked||!server?.connected)break;let service;const serviceStart=performance.now();const entry={id:s.id,status:'unavailable',characteristics:[]};
   try{service=await timed(server.getPrimaryService(s.id),4000);entry.status='found';discovered.set(s.id,service);
    try{const chars=await timed(service.getCharacteristics(),4000);entry.characteristics=chars.map(x=>({uuid:x.uuid,read:!!x.properties.read,write:!!(x.properties.write||x.properties.writeWithoutResponse),notify:!!(x.properties.notify||x.properties.indicate)}))}catch{}
   }catch(e){entry.status=e?.name==='TimeoutError'?'timeout':'unavailable';if(entry.status==='timeout'){entry.elapsedMs=performance.now()-serviceStart;ble.services.push(entry);showServices();log('一次服务读取超时，停止继续探测',true);break}}
   entry.elapsedMs=performance.now()-serviceStart;ble.services.push(entry);showServices();
  }
  if(device===picked && server?.connected){step('stepDiscover','done');pill('bleStatus','深度诊断中','warn');await deepProbe(picked,discovered);if(device===picked && server?.connected){pill('bleStatus','已连接','green');log('深度诊断结束；未更改灯具设置')}}
 }catch(e){ble.error=errorKind(e);ble.connected=false;pill('bleStatus',ble.error==='NotFoundError'?'未选择设备':'连接未完成','error');log(ble.error==='NotFoundError'?'设备选择已取消或未发现设备':'连接错误：'+ble.error,true);if(device?.gatt?.connected)device.gatt.disconnect()}
 finally{ui.bleBusy=false;buttons()}
}
async function deepProbe(picked,discovered){
 const summary=[];await readDeviceInformation(picked,discovered.get(SERVICES[4].id));if(device!==picked||!server?.connected)return;let started=performance.now();
 const battery=discovered.get(SERVICES[5].id);
 if(battery){try{const c=await timed(battery.getCharacteristic(0x2a19),2000);if(!c.properties.read)throw Error('not readable');const v=await timed(c.readValue(),2000);const value=v.byteLength===1?v.getUint8(0):-1;if(value<0||value>100)throw Error('invalid value');ble.probes.push({kind:'battery',status:'ok',value,elapsedMs:performance.now()-started});summary.push('电量 '+value+'%')}catch(e){ble.probes.push({kind:'battery',status:e.name==='TimeoutError'?'timeout':'unavailable',elapsedMs:performance.now()-started});summary.push('电量未取得')}}
 else ble.probes.push({kind:'battery',status:'skipped'});
 const uart=discovered.get(SERVICES[2].id);
 // Do not send experimental private commands to an arbitrary USR-IOT peripheral.
 // Exactly one documented Nanlite model must be explicitly declared by the tester.
 const opted=allowsUartProbe(ble);
 if(uart&&opted&&device===picked&&server?.connected){
  const sequence=crypto.getRandomValues(new Uint8Array(1))[0];started=performance.now();let rx,listener,count=0,sent=false;
  try{
   rx=await timed(uart.getCharacteristic('0003cdd1-0000-1000-8000-00805f9b0131'),2000);
   const tx=await timed(uart.getCharacteristic('0003cdd2-0000-1000-8000-00805f9b0131'),2000);
   if(!(rx.properties.notify||rx.properties.indicate)||!(tx.properties.write||tx.properties.writeWithoutResponse))throw Error('UART properties unavailable');
   let buffer=[];let resolveResponse;
   const response=new Promise(resolve=>{resolveResponse=resolve});
   listener=ev=>{count++;if(count>500)return;const v=ev.target.value;if(!v)return;buffer.push(...new Uint8Array(v.buffer,v.byteOffset,v.byteLength));if(buffer.length>128)buffer=buffer.slice(-64);
    while(buffer.length>=17){if(buffer[0]!==250||buffer[1]!==85){buffer.shift();continue}const frame=buffer.splice(0,17);const decoded=validateBrightnessResponse(frame,sequence);if(decoded){resolveResponse(decoded);break}}};
   rx.addEventListener('characteristicvaluechanged',listener);
   await timed(rx.startNotifications(),2000);
   if(device!==picked||!server?.connected)throw Error('disconnected');
   const frame=uartReadBrightness(sequence);
   log('PavoTube II 6C UART：发送只读亮度查询');
   if(tx.properties.write&&typeof tx.writeValueWithResponse==='function')await timed(tx.writeValueWithResponse(frame),2000);
   else if(typeof tx.writeValueWithoutResponse==='function')await timed(tx.writeValueWithoutResponse(frame),2000);
   else await timed(tx.writeValue(frame),2000);
   sent=true;
   const decoded=await timed(response,3500);
   ble.probes.push({kind:'uart_brightness',status:'ok',sequence,sent,brightness:decoded.brightness_pct,elapsedMs:performance.now()-started});
   summary.push('亮度只读回包 '+decoded.brightness_pct+'%');
  }catch(e){ble.probes.push({kind:'uart_brightness',status:e.name==='TimeoutError'?'timeout':'error',sequence,sent,elapsedMs:performance.now()-started});summary.push('UART 只读查询未确认')}
  finally{if(rx&&listener){rx.removeEventListener('characteristicvaluechanged',listener);try{if(server?.connected)await timed(rx.stopNotifications(),1000)}catch{}}ble.probes.push({kind:'uart_feedback',status:'ok',count,elapsedMs:performance.now()-started})}
 }else{ble.probes.push({kind:'uart_brightness',status:'skipped'});summary.push('专有协议只读查询尚未适用；未自动写入')}
 renderIdentity();text('deepResult','深度诊断：'+summary.join('；')+'。原始未知报文、认证与 Mesh 密钥不会导出。');
}
async function pulseBle(){
 if(!canBlePulse()||ui.pulseBusy)return;
 ui.pulseBusy=true;buttons();
 const picked=device;let rx,listener,tx,resolveRead,expectedSeq=null,original=null,reduced=null,attempted=false,dimVerified=false,restoreSent=false,restoreVerified=false;
 let status='not_eligible';
 const linked=()=>device===picked&&server?.connected;
 const send=async frame=>{
  if(!linked())throw Error('disconnected');
  if(tx.properties.write&&typeof tx.writeValueWithResponse==='function')return timed(tx.writeValueWithResponse(frame),1200);
  if(tx.properties.writeWithoutResponse&&typeof tx.writeValueWithoutResponse==='function')return timed(tx.writeValueWithoutResponse(frame),1200);
  throw Error('write unavailable');
 };
 let sequence=crypto.getRandomValues(new Uint8Array(1))[0];
 const nextSequence=()=>sequence++ & 255;
 let buffer=[];
 const read=async ()=>{
  buffer=[];
  const seq=nextSequence();expectedSeq=seq;
  const response=new Promise(resolve=>{resolveRead=resolve});
  try{await send(uartReadBrightness(seq));return (await timed(response,1500)).brightness_pct}
  finally{expectedSeq=null;resolveRead=null}
 };
 try{
  const uart=await timed(server.getPrimaryService(SERVICES[2].id),1800);
  rx=await timed(uart.getCharacteristic('0003cdd1-0000-1000-8000-00805f9b0131'),1800);tx=await timed(uart.getCharacteristic('0003cdd2-0000-1000-8000-00805f9b0131'),1800);
  if(!(rx.properties.notify||rx.properties.indicate)||!(tx.properties.write||tx.properties.writeWithoutResponse))throw Error('UART unavailable');
  listener=e=>{const v=e.target.value;if(!v||expectedSeq===null)return;buffer.push(...new Uint8Array(v.buffer,v.byteOffset,v.byteLength));if(buffer.length>128)buffer=buffer.slice(-64);
   while(buffer.length>=17){if(buffer[0]!==250||buffer[1]!==85){buffer.shift();continue}const frame=buffer.splice(0,17);const decoded=validateBrightnessResponse(frame,expectedSeq);if(decoded){resolveRead?.(decoded);break}}};
  rx.addEventListener('characteristicvaluechanged',listener);await timed(rx.startNotifications(),1800);
  original=await read();reduced=dimLevel(original);if(reduced===null)throw Error('light not eligible');
  attempted=true;status='send_failed';
  await send(uartWriteBrightness(nextSequence(),reduced));
  status='unconfirmed';
  await sleep(700);
  try{
   const observed=await read();
   dimVerified=observed===reduced;
   // A third value (including zero) may be a manual change. Do not undo it.
   if(!dimVerified&&observed!==original)status='state_changed';
  }catch{}
 }catch(e){if(attempted)log('UART 降亮度未完全确认',true)}
 finally{
  if(attempted&&status!=='state_changed'){
   // An ambiguous write can still have reached the fixture.
   for(let i=0;i<2&&!restoreSent&&linked();i++)try{await send(uartWriteBrightness(nextSequence(),original));restoreSent=true}catch{}
   if(restoreSent&&linked())try{restoreVerified=(await read())===original}catch{}
   status=!restoreSent?'restore_failed':dimVerified&&restoreVerified?'verified':status==='send_failed'?'send_failed':'unconfirmed';
  }
  if(rx&&listener){rx.removeEventListener('characteristicvaluechanged',listener);if(linked())try{await timed(rx.stopNotifications(),800)}catch{}}
  setPulseResult('ble',{status,original,reduced,restoreSent,restoreVerified,dimVerified});
  ui.pulseBusy=false;buttons();
 }
}
function clearFw(){fw={opened:false,everOpened:false,events:[],devices:[],count:null,state:null,mesh:null,testCap:false,testSlots:[]};$('serialPulseResult').hidden=true;$('serialVisual').hidden=true;renderTestSlots();text('fwBt','—');text('fwPaired','—');text('fwTx','—');text('fwCount','—');text('fwTransport','—');text('fwModel','—');pill('serialStatus','未连接');pill('scanStatus','未扫描');emptyBody('scanBody',5,'等待固件扫描返回结果。')}
function renderTestSlots(){
 const select=$('pulseSlot'),previous=select.value;select.replaceChildren(new Option(fw.testCap?'请选择灯位':'请先连接支持测试的新固件',''));
 for(const slot of fw.testSlots||[]){const option=new Option('灯位 '+(slot.index+1)+' / '+(slot.model||'未确认型号')+' / '+slot.transport+' / '+slot.level+'%'+(slot.eligible?'':'（当前不可测试）'),String(slot.index));option.disabled=!slot.eligible;select.add(option)}
 if([...select.options].some(x=>x.value===previous&&!x.disabled))select.value=previous;
}
function renderFw(){
 const st=fw.state;if(st){text('fwTransport',st.transport??'旧版固件未提供');text('fwModel',st.model?st.model+(st.manual?'（手动配置）':''):'—')}
 const m=fw.mesh;if(m){text('fwBt',m.bt===1?'已就绪':m.bt===0?'未就绪':'—');text('fwPaired',(m.paired??'—')+' / '+(m.online??'—'));text('fwTx',[m.tx,m.tx_err,m.rx].map(x=>x??'—').join(' / '))}
 if(fw.count!==null)text('fwCount',fw.count+' 台（固件返回）');
 if(!fw.devices.length){emptyBody('scanBody',5,fw.count===0?'固件返回 0 台。请检查灯具开机、蓝牙及广播状态。':'等待固件扫描列表。');return}
 $('scanBody').replaceChildren();for(const x of fw.devices){const tr=document.createElement('tr');cell(tr,x.index);cell(tr,x.brand+' / '+x.model);cell(tr,x.rssi??'—');cell(tr,x.bearer);cell(tr,x.pairable===null?'未知':x.pairable?'是':'否',x.pairable?'good-text':'muted');$('scanBody').append(tr)}
}
function handleSerial(line){const event=parseFirmwareLine(line.replace(/\r$/,''));if(!event)return;
 switch(event.type){
 case 'test-cap':fw.testCap=true;fw.testSlots=[];renderTestSlots();break;
 case 'test-slot':fw.testSlots=fw.testSlots.filter(s=>s.index!==event.value.index);fw.testSlots.push(event.value);renderTestSlots();break;
 case 'test-list-end':renderTestSlots();break;
 case 'test-result':
  if(fw.pendingSlot!==event.value.slot||fw.controlTest)return;
  setPulseResult('serial',event.value);
  break;
 case 'state':fw.state=event.value;log('收到真实固件 STATE');break;
 case 'mesh':fw.mesh=event.value;log('收到真实固件 MESH STATUS');break;
 case 'count':fw.count=event.value;fw.devices=[];log('固件返回扫描数量：'+event.value);break;
 case 'device':fw.devices=fw.devices.filter(d=>d.index!==event.value.index);fw.devices.push(event.value);break;
 case 'scan':fw.scanning=event.value;pill('scanStatus',event.value?'扫描中':'扫描已停止',event.value?'warn':'green');break;
 case 'error':log(event.value,true);break;
 case 'invalid':log('固件 '+event.value+' 返回无法解析（可能版本不同）',true);break}
 renderFw();buttons()
}
async function readLoop(current){const decoder=new TextDecoder();try{while(current===port&&reader){const {value,done}=await reader.read();if(done)break;serialBuffer+=decoder.decode(value,{stream:true});const lines=serialBuffer.split('\n');serialBuffer=lines.pop();if(serialBuffer.length>8192)serialBuffer='';for(const line of lines)handleSerial(line)}}catch(e){if(!serialClosing){log('串口读取异常：'+errorKind(e),true);pill('serialStatus','通信异常','error')}}finally{fw.opened=false;if(!serialClosing&&current===port){pill('serialStatus','串口读取结束','warn');buttons()}}}
function recordCommand(command,status,atMs){
 if(!COMMANDS.includes(command))return;
 fw.events.push({command,status,atMs});
 if(fw.events.length>30)fw.events.shift();
}
async function sendSerial(command,explicitPulse=false){if(!COMMANDS.includes(command)&&!(explicitPulse&&/^MESH TEST PULSE [0-9]$/.test(command)))throw new Error('Disallowed command');if(!writer)throw new Error('Port unavailable');const atMs=performance.now();try{await writer.write(new TextEncoder().encode(command+'\n'));recordCommand(command,'sent',atMs);log('发送 '+command)}catch(e){recordCommand(command,'error',atMs);throw e}}
async function closeSerial(){if(!port||serialClosing)return;serialClosing=true;scanGeneration++;buttons();const current=port;try{if(writer&&(fw.scanning||ui.serialScan)){try{await sendSerial('MESH SCAN OFF')}catch{}}if(reader)await reader.cancel().catch(()=>{});if(readTask)await readTask.catch(()=>{});if(reader)reader.releaseLock();if(writer)writer.releaseLock();try{await current.close()}catch{}}finally{port=null;reader=null;writer=null;readTask=null;fw.opened=false;fw.scanning=false;ui.serialScan=false;ui.serialBusy=false;serialClosing=false;serialBuffer='';pill('serialStatus','已断开','warn');pill('scanStatus','扫描已停止');log('USB 串口已关闭');buttons()}}
async function openSerial(){
 if(!environment.serial||port||ui.serialBusy||ui.pulseBusy)return;ui.serialBusy=true;buttons();clearFw();pill('serialStatus','选择开发板','warn');
 try{port=await navigator.serial.requestPort({filters:[{usbVendorId:0x303a}]});await port.open({baudRate:115200,bufferSize:4096});
  if(!port.readable||!port.writable)throw new Error('Serial streams unavailable');
  reader=port.readable.getReader();writer=port.writable.getWriter();serialBuffer='';fw.opened=true;fw.everOpened=true;pill('serialStatus','USB 已打开','green');log('开发板串口已打开，115200 baud');readTask=readLoop(port);await sendSerial('STATE');await sleep(350);await sendSerial('MESH STATUS');await sleep(350);ui.serialBusy=false;await scanSerial();
 }catch(e){log('串口连接未完成：'+errorKind(e),true);if(port){try{await closeSerial()}catch{port=null}}pill('serialStatus','连接未完成','error')}
 finally{ui.serialBusy=false;buttons()}
}
async function oneCommand(cmd){if(!fw.opened||ui.serialBusy||ui.serialScan)return;ui.serialBusy=true;buttons();try{await sendSerial(cmd);await sleep(350)}catch(e){log('命令发送失败：'+errorKind(e),true)}finally{ui.serialBusy=false;buttons()}}
async function scanSerial(){if(!fw.opened||ui.serialBusy||ui.serialScan)return;const generation=++scanGeneration;ui.serialScan=true;fw.count=null;fw.devices=[];text('fwCount','扫描中…');renderFw();pill('scanStatus','扫描中','warn');buttons();
 try{await sendSerial('MESH SCAN ON');await sleep(6000);if(generation===scanGeneration&&fw.opened){await sendSerial('MESH SCAN LIST');await sleep(500)}}
 catch(e){log('扫描未完成：'+errorKind(e),true)}
 finally{if(generation===scanGeneration){try{if(writer){await sendSerial('MESH SCAN OFF');await sleep(250);if(fw.opened)await sendSerial('MESH TEST LIST')}}catch{log('未能确认扫描停止，请在板上退出扫描',true)}ui.serialScan=false;buttons()}}
}
async function pulseSerial(){
 const slot=fw.testSlots?.find(s=>s.eligible&&String(s.index)===$('pulseSlot').value);
 if(!fw.opened||!fw.testCap||!slot||ui.pulseBusy||ui.serialScan||ui.serialBusy)return;
 ui.pulseBusy=true;buttons();fw.pendingSlot=slot.index;fw.controlTest=null;$('serialVisual').hidden=true;$('serialPulseResult').hidden=false;text('serialPulseResult','正在等待固件完成单次亮度变化与恢复…');
 try{
  await sendSerial('MESH TEST PULSE '+slot.index,true);
  const deadline=performance.now()+8000;
  while(!fw.controlTest&&fw.opened&&performance.now()<deadline)await sleep(100);
  if(!fw.controlTest)setPulseResult('serial',{slot:slot.index,status:'timeout',restoreSent:false});
 }catch(e){if(!fw.controlTest)setPulseResult('serial',{slot:slot.index,status:'send_failed',restoreSent:false})}
 finally{fw.pendingSlot=null;ui.pulseBusy=false;if(fw.opened)await oneCommand('MESH TEST LIST');buttons()}
}
function getReport(){return makeReport({ble,firmware:fw,brand:$('brand').value,series:$('series').value,fixtureModel:$('fixtureModel').value,model:$('model').value,notes:$('notes').value,firmwareLabel:$('firmwareLabel').value,environment})}
async function uploadReport(){
 if(ui.uploadBusy||!$('uploadConsent').checked)return;
 const report=getReport();
 ui.uploadBusy=true;buttons();const result=$('uploadResult');result.hidden=false;result.textContent='正在通过 HTTPS 上传脱敏报告…';
 const controller=new AbortController();const timeout=setTimeout(()=>controller.abort(),15000);
 try{
  const resp=await fetch('/api/reports',{method:'POST',headers:{'Content-Type':'application/json'},credentials:'omit',cache:'no-store',body:JSON.stringify({consent:true,report}),signal:controller.signal});
  if(!resp.ok)throw new Error(resp.status===429?'上传频率过高，请稍后重试。':resp.status===400?'报告格式无效，请重新诊断。':resp.status===413?'报告超出大小限制。':'服务器暂时无法保存，请重试或下载本地备份。');
  const data=await resp.json();if(!data.ok||!/^[-a-f0-9]{36}$/.test(data.id))throw new Error('未收到有效的上传回执，请下载本地备份。');
  result.textContent='上传成功。报告编号：'+data.id;result.classList.add('good');$('uploadConsent').checked=false;log('诊断报告已上传，编号 '+data.id);
 }catch(e){result.textContent=e.name==='AbortError'?'上传超时，服务器可能已收到；请稍后再试或保留本地备份。':(e.message||'上传失败。');result.classList.remove('good');log('报告上传未确认',true)}
 finally{clearTimeout(timeout);ui.uploadBusy=false;buttons()}
}
function exportReport(){const blob=new Blob([JSON.stringify(getReport(),null,2)],{type:'application/json'});const url=URL.createObjectURL(blob);const a=document.createElement('a');a.href=url;a.download='ble-lighting-diagnostic-'+new Date().toISOString().replace(/[:.]/g,'-')+'.json';document.body.append(a);a.click();a.remove();setTimeout(()=>URL.revokeObjectURL(url),3000);log('诊断报告已导出（未上传）')}
$('bleTab').addEventListener('click',()=>mode('ble'));$('serialTab').addEventListener('click',()=>mode('serial'));$('choose').addEventListener('click',chooseBle);$('disconnect').addEventListener('click',closeBle);$('serialConnect').addEventListener('click',openSerial);$('serialDisconnect').addEventListener('click',closeSerial);$('serialState').addEventListener('click',()=>oneCommand('STATE'));$('serialMesh').addEventListener('click',()=>oneCommand('MESH STATUS'));$('serialList').addEventListener('click',()=>oneCommand('MESH SCAN LIST'));$('serialScan').addEventListener('click',scanSerial);$('export').addEventListener('click',exportReport);$('upload').addEventListener('click',uploadReport);$('blePulse').addEventListener('click',pulseBle);$('serialPulse').addEventListener('click',pulseSerial);$('pulseSlot').addEventListener('change',buttons);$('refreshTestSlots').addEventListener('click',()=>oneCommand('MESH TEST LIST'));$('bleSeen').addEventListener('click',()=>visualResult('ble',true));$('bleNotSeen').addEventListener('click',()=>visualResult('ble',false));$('serialSeen').addEventListener('click',()=>visualResult('serial',true));$('serialNotSeen').addEventListener('click',()=>visualResult('serial',false));$('uploadConsent').addEventListener('change',buttons);
$('clear').addEventListener('click',()=>{if(device||port)return;clearBle();clearFw();$('brand').value='';fillSelect($('series'),[],'请先选择厂商');fillSelect($('fixtureModel'),[],'请先选择系列');$('model').value='';updateModelEvidence();$('notes').value='';$('firmwareLabel').value='';$('uploadConsent').checked=false;$('uploadResult').hidden=true;$('log').replaceChildren();log('已清除本次诊断记录');buttons()});
if(navigator.serial)navigator.serial.addEventListener('disconnect',e=>{if(e.target===port||e.port===port){log('开发板连接断开',true);void closeSerial()}});
window.addEventListener('pagehide',()=>{try{if(device?.gatt?.connected)device.gatt.disconnect()}catch{}});
text('webVersion',WEB_VERSION);text('baseCommit',BASE_COMMIT.slice(0,7));initCatalog();clearBle();clearFw();capabilities();buttons();log('诊断台已就绪');
