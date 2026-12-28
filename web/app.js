import {WEB_VERSION,BASE_COMMIT,SERVICES,SERVICE_IDS,COMMANDS,classify,parseFirmwareLine,makeReport} from './diagnostics.js';
const $=id=>document.getElementById(id);
const ui={mode:'ble',bleBusy:false,serialBusy:false,serialScan:false};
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
function capabilities(){const e=$('browserNotice');const available=[];if(environment.bluetooth)available.push('Web Bluetooth');if(environment.serial)available.push('Web Serial');if(!environment.secure){e.textContent='当前页面不是安全上下文。请通过 HTTPS 或 localhost 打开。';return}e.textContent=available.length?'浏览器能力：'+available.join(' / ')+' 可用；实际访问仍需选择设备授权。':'当前浏览器不支持 Web Bluetooth / Web Serial，请用桌面 Chrome 或 Edge 打开。';if(available.length)e.classList.add('good')}
function buttons(){$('choose').disabled=!environment.secure||!environment.bluetooth||ui.bleBusy||!!ble.connected;$('disconnect').disabled=!device;$('serialConnect').disabled=!environment.secure||!environment.serial||ui.serialBusy||!!port;$('serialDisconnect').disabled=!port||serialClosing;document.querySelectorAll('.serial-action').forEach(b=>b.disabled=!fw.opened||ui.serialBusy||ui.serialScan);$('clear').disabled=!!device||!!port||ui.bleBusy||ui.serialBusy}
function mode(m){ui.mode=m;for(const [key,el] of [['ble','bleTab'],['serial','serialTab']]){$(el).classList.toggle('active',key===m);$(el).setAttribute('aria-pressed',key===m?'true':'false');$(key+'Panel').hidden=key!==m}}
function cell(row,str,cls){const td=document.createElement('td');td.textContent=str;if(cls)td.className=cls;row.append(td);return td}
function emptyBody(id,cols,msg){const tr=document.createElement('tr');const td=cell(tr,msg,'empty');td.colSpan=cols;$(id).replaceChildren(tr)}
function showServices(){const rows=ble.services||[];if(!rows.length){emptyBody('servicesBody',3,'连接设备后自动检测已授权服务。');return}
 const body=$('servicesBody');body.replaceChildren();for(const s of rows){const row=document.createElement('tr');const td=cell(row,SERVICES.find(x=>x.id===s.id)?.name||s.id);const code=document.createElement('code');code.textContent=s.id;td.append(code);
 cell(row,s.status==='found'?'可见':s.status==='timeout'?'读取超时':'未取得',s.status==='found'?'good-text':'muted');const c=cell(row,'');for(const x of s.characteristics||[]){const code=document.createElement('code');code.textContent=x.uuid+' ['+[x.read?'R':'',x.write?'W':'',x.notify?'N':''].filter(Boolean).join('/')+']';c.append(code)}if(!c.children.length)c.textContent='—';body.append(row)}
 const p=classify(rows);pill('bleProtocol',p.label,p.kind==='unknown'?'warn':'green');text('protocolEvidence',p.evidence);text('serviceCount',rows.filter(x=>x.status==='found').length)
}
function clearBle(){ble={selected:false,connected:false,everConnected:false,services:[]};text('deviceName','—');text('latency','—');text('serviceCount','—');text('protocolEvidence','未检测');pill('bleProtocol','待识别');['stepSelect','stepConnect','stepDiscover'].forEach(id=>step(id,''));pill('bleStatus','未连接');showServices()}
function onBleDisconnected(){ble.connected=false;server=null;pill('bleStatus','已断开','warn');log('GATT 连接已断开');buttons()}
async function closeBle(){const old=device;device=null;server=null;ble.connected=false;if(old){old.removeEventListener('gattserverdisconnected',onBleDisconnected);if(old.gatt?.connected)old.gatt.disconnect()}pill('bleStatus','已断开','warn');log('已断开网页蓝牙连接');buttons()}
async function chooseBle(){
 if(ui.bleBusy||ble.connected)return;
 // requestDevice must run in the direct click activation, before any awaited work.
 if(device){device.removeEventListener('gattserverdisconnected',onBleDisconnected);try{if(device.gatt?.connected)device.gatt.disconnect()}catch{}device=null;server=null}
 clearBle();ui.bleBusy=true;buttons();step('stepSelect','pending');pill('bleStatus','等待选择','warn');
 try{
  const options=$('filter').value==='all'?{acceptAllDevices:true,optionalServices:SERVICE_IDS}:{filters:SERVICES.filter(x=>x.kind!=='info').map(x=>({services:[x.id]})),optionalServices:SERVICE_IDS};
  const picked=await navigator.bluetooth.requestDevice(options);
  device=picked;ble.selected=true;text('deviceName',picked.name||'未广播名称');step('stepSelect','done');step('stepConnect','pending');pill('bleStatus','正在连接','warn');log('设备已由本地用户授权选择');
  picked.addEventListener('gattserverdisconnected',onBleDisconnected);
  if(!picked.gatt)throw Object.assign(new Error('gatt unavailable'),{name:'NotSupportedError'});
  const start=performance.now();
  const connection=picked.gatt.connect();
  let abandoned=false;connection.then(s=>{if(abandoned||device!==picked){try{s.disconnect()}catch{}}}).catch(()=>{});
  try{server=await timed(connection,12000)}catch(e){abandoned=true;throw e}
  if(device!==picked){server.disconnect();return}
  ble.connected=true;ble.everConnected=true;ble.connectMs=performance.now()-start;text('latency',Math.round(ble.connectMs)+' ms');step('stepConnect','done');step('stepDiscover','pending');pill('bleStatus','已连接，读取服务','green');log('GATT 连接建立成功');
  for(const s of SERVICES){if(device!==picked||!server?.connected)break;let service;const entry={id:s.id,status:'unavailable',characteristics:[]};
   try{service=await timed(server.getPrimaryService(s.id),4000);entry.status='found';
    try{const chars=await timed(service.getCharacteristics(),4000);entry.characteristics=chars.map(x=>({uuid:x.uuid,read:!!x.properties.read,write:!!(x.properties.write||x.properties.writeWithoutResponse),notify:!!(x.properties.notify||x.properties.indicate)}))}catch{}
   }catch(e){entry.status=e?.name==='TimeoutError'?'timeout':'unavailable';if(entry.status==='timeout'){ble.services.push(entry);showServices();log('一次服务读取超时，停止继续探测',true);break}}
   ble.services.push(entry);showServices();
  }
  if(device===picked && server?.connected){step('stepDiscover','done');pill('bleStatus','已连接','green');log('服务探测结束；未发送灯控指令')}
 }catch(e){ble.error=errorKind(e);ble.connected=false;pill('bleStatus',ble.error==='NotFoundError'?'未选择设备':'连接未完成','error');log(ble.error==='NotFoundError'?'设备选择已取消或未发现设备':'连接错误：'+ble.error,true);if(device?.gatt?.connected)device.gatt.disconnect()}
 finally{ui.bleBusy=false;buttons()}
}
function clearFw(){fw={opened:false,everOpened:false,devices:[],count:null,state:null,mesh:null};text('fwBt','—');text('fwPaired','—');text('fwTx','—');text('fwCount','—');pill('serialStatus','未连接');pill('scanStatus','未扫描');emptyBody('scanBody',5,'等待固件扫描返回结果。')}
function renderFw(){
 const m=fw.mesh;if(m){text('fwBt',m.bt===1?'已就绪':m.bt===0?'未就绪':'—');text('fwPaired',(m.paired??'—')+' / '+(m.online??'—'));text('fwTx',[m.tx,m.tx_err,m.rx].map(x=>x??'—').join(' / '))}
 if(fw.count!==null)text('fwCount',fw.count+' 台（固件返回）');
 if(!fw.devices.length){emptyBody('scanBody',5,fw.count===0?'固件返回 0 台。请检查灯具开机、蓝牙及广播状态。':'等待固件扫描列表。');return}
 $('scanBody').replaceChildren();for(const x of fw.devices){const tr=document.createElement('tr');cell(tr,x.index);cell(tr,x.brand+' / '+x.model);cell(tr,x.rssi??'—');cell(tr,x.bearer);cell(tr,x.pairable===null?'未知':x.pairable?'是':'否',x.pairable?'good-text':'muted');$('scanBody').append(tr)}
}
function handleSerial(line){const event=parseFirmwareLine(line.replace(/\r$/,''));if(!event)return;
 switch(event.type){
 case 'state':fw.state=event.value;log('收到真实固件 STATE');break;
 case 'mesh':fw.mesh=event.value;log('收到真实固件 MESH STATUS');break;
 case 'count':fw.count=event.value;fw.devices=[];log('固件返回扫描数量：'+event.value);break;
 case 'device':fw.devices=fw.devices.filter(d=>d.index!==event.value.index);fw.devices.push(event.value);break;
 case 'scan':fw.scanning=event.value;pill('scanStatus',event.value?'扫描中':'扫描已停止',event.value?'warn':'green');break;
 case 'error':log(event.value,true);break;
 case 'invalid':log('固件 '+event.value+' 返回无法解析（可能版本不同）',true);break}
 renderFw()
}
async function readLoop(current){const decoder=new TextDecoder();try{while(current===port&&reader){const {value,done}=await reader.read();if(done)break;serialBuffer+=decoder.decode(value,{stream:true});const lines=serialBuffer.split('\n');serialBuffer=lines.pop();if(serialBuffer.length>8192)serialBuffer='';for(const line of lines)handleSerial(line)}}catch(e){if(!serialClosing){log('串口读取异常：'+errorKind(e),true);pill('serialStatus','通信异常','error')}}finally{fw.opened=false;if(!serialClosing&&current===port){pill('serialStatus','串口读取结束','warn');buttons()}}}
async function sendSerial(command){if(!COMMANDS.includes(command))throw new Error('Disallowed command');if(!writer)throw new Error('Port unavailable');await writer.write(new TextEncoder().encode(command+'\n'));log('发送 '+command)}
async function closeSerial(){if(!port||serialClosing)return;serialClosing=true;scanGeneration++;buttons();const current=port;try{if(writer&&(fw.scanning||ui.serialScan)){try{await sendSerial('MESH SCAN OFF')}catch{}}if(reader)await reader.cancel().catch(()=>{});if(readTask)await readTask.catch(()=>{});if(reader)reader.releaseLock();if(writer)writer.releaseLock();try{await current.close()}catch{}}finally{port=null;reader=null;writer=null;readTask=null;fw.opened=false;fw.scanning=false;ui.serialScan=false;ui.serialBusy=false;serialClosing=false;serialBuffer='';pill('serialStatus','已断开','warn');pill('scanStatus','扫描已停止');log('USB 串口已关闭');buttons()}}
async function openSerial(){
 if(!environment.serial||port||ui.serialBusy)return;ui.serialBusy=true;buttons();clearFw();pill('serialStatus','选择开发板','warn');
 try{port=await navigator.serial.requestPort({filters:[{usbVendorId:0x303a}]});await port.open({baudRate:115200,bufferSize:4096});
  if(!port.readable||!port.writable)throw new Error('Serial streams unavailable');
  reader=port.readable.getReader();writer=port.writable.getWriter();serialBuffer='';fw.opened=true;fw.everOpened=true;pill('serialStatus','USB 已打开','green');log('开发板串口已打开，115200 baud');readTask=readLoop(port);
 }catch(e){log('串口连接未完成：'+errorKind(e),true);if(port){try{await closeSerial()}catch{port=null}}pill('serialStatus','连接未完成','error')}
 finally{ui.serialBusy=false;buttons()}
}
async function oneCommand(cmd){if(!fw.opened||ui.serialBusy||ui.serialScan)return;ui.serialBusy=true;buttons();try{await sendSerial(cmd);await sleep(350)}catch(e){log('命令发送失败：'+errorKind(e),true)}finally{ui.serialBusy=false;buttons()}}
async function scanSerial(){if(!fw.opened||ui.serialBusy||ui.serialScan)return;const generation=++scanGeneration;ui.serialScan=true;fw.count=null;fw.devices=[];text('fwCount','扫描中…');renderFw();pill('scanStatus','扫描中','warn');buttons();
 try{await sendSerial('MESH SCAN ON');await sleep(6000);if(generation===scanGeneration&&fw.opened){await sendSerial('MESH SCAN LIST');await sleep(500)}}
 catch(e){log('扫描未完成：'+errorKind(e),true)}
 finally{if(generation===scanGeneration){try{if(writer)await sendSerial('MESH SCAN OFF')}catch{log('未能确认扫描停止，请在板上退出扫描',true)}ui.serialScan=false;buttons()}}
}
function getReport(){return makeReport({ble,firmware:fw,model:$('model').value,notes:$('notes').value,firmwareLabel:$('firmwareLabel').value,environment})}
function exportReport(){const blob=new Blob([JSON.stringify(getReport(),null,2)],{type:'application/json'});const url=URL.createObjectURL(blob);const a=document.createElement('a');a.href=url;a.download='ble-lighting-diagnostic-'+new Date().toISOString().replace(/[:.]/g,'-')+'.json';document.body.append(a);a.click();a.remove();setTimeout(()=>URL.revokeObjectURL(url),3000);log('诊断报告已导出（未上传）')}
$('bleTab').addEventListener('click',()=>mode('ble'));$('serialTab').addEventListener('click',()=>mode('serial'));$('choose').addEventListener('click',chooseBle);$('disconnect').addEventListener('click',closeBle);$('serialConnect').addEventListener('click',openSerial);$('serialDisconnect').addEventListener('click',closeSerial);$('serialState').addEventListener('click',()=>oneCommand('STATE'));$('serialMesh').addEventListener('click',()=>oneCommand('MESH STATUS'));$('serialList').addEventListener('click',()=>oneCommand('MESH SCAN LIST'));$('serialScan').addEventListener('click',scanSerial);$('export').addEventListener('click',exportReport);
$('clear').addEventListener('click',()=>{if(device||port)return;clearBle();clearFw();$('model').value='';$('notes').value='';$('firmwareLabel').value='';$('log').replaceChildren();log('已清除本次诊断记录');buttons()});
if(navigator.serial)navigator.serial.addEventListener('disconnect',e=>{if(e.target===port||e.port===port){log('开发板连接断开',true);void closeSerial()}});
window.addEventListener('pagehide',()=>{try{if(device?.gatt?.connected)device.gatt.disconnect()}catch{}});
text('webVersion',WEB_VERSION);text('baseCommit',BASE_COMMIT.slice(0,7));clearBle();clearFw();capabilities();buttons();log('诊断台已就绪');
