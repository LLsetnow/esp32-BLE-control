/* Optional browser smoke test: run against localhost; no real hardware.
 * Set PLAYWRIGHT_PATH if Playwright is supplied by external tooling.
 */
const assert=require('node:assert/strict');
const fs=require('node:fs/promises');
const {chromium}=require(process.env.PLAYWRIGHT_PATH||'playwright');
(async()=>{
 const browser=await chromium.launch({headless:true,...(process.env.CHROME_BIN?{executablePath:process.env.CHROME_BIN}:{})});
 try{
 const page=await browser.newPage({viewport:{width:1366,height:980},acceptDownloads:true});
 const errors=[];page.on('pageerror',e=>errors.push(e.message));
 await page.addInitScript(()=>{
  const mock=new EventTarget();mock.name='fixture private example';mock.id='test-id';
  const rx=new EventTarget();rx.properties={notify:true};rx.uuid='0003cdd1-0000-1000-8000-00805f9b0131';rx.startNotifications=async()=>rx;rx.stopNotifications=async()=>rx;
  let lampLevel=50;
  window.mockName=name=>{mock.name=name};
  window.uartRequests=0;
  window.pulseWrites=[];window.serialPulseWrites=[];
  const tx={uuid:'0003cdd2-0000-1000-8000-00805f9b0131',properties:{write:true},async writeValueWithResponse(frame){window.uartRequests++;if(frame[7]!==1||frame[8]!==1)throw Error('unexpected parameter');if(frame[6]===4){if(frame[9]!==0||frame[10]<1||frame[10]>100||frame[12]!==4)throw Error('bad write');lampLevel=frame[10];window.pulseWrites.push(lampLevel);if(window.manualOff)lampLevel=0;if(window.failNextDim&&lampLevel===25){window.failNextDim=false;throw Error('ambiguous write accepted then failed')}return}if(frame[6]!==1)throw Error('not read or brightness write');const b=Uint8Array.from([250,85,0,17,1,frame[5],2,1,1,0,lampLevel,0,0,0,0,13,10]);const sum=b.slice(0,13).reduce((a,v)=>a+v,1);b[13]=sum>>8;b[14]=sum&255;rx.value=new DataView(b.buffer);rx.dispatchEvent(new Event('characteristicvaluechanged'))}};
  const uart={async getCharacteristics(){return [rx,tx]},async getCharacteristic(id){return id===rx.uuid?rx:tx}};

  mock.gatt={connected:false,async connect(){this.connected=true;return this},disconnect(){this.connected=false;mock.dispatchEvent(new Event('gattserverdisconnected'))},async getPrimaryService(id){if(id.startsWith('0003cdd0'))return uart;throw new DOMException('Not found','NotFoundError')}};
  Object.defineProperty(navigator,'bluetooth',{configurable:true,value:{async requestDevice(){return mock}}});
  const serial=new EventTarget();let controller;const port={async open(){port.readable=new ReadableStream({start(c){controller=c}});port.writable=new WritableStream({write(chunk){const command=new TextDecoder().decode(chunk).trim();let reply='';if(command==='STATE')reply='STATE {"frames":31,"psram_kb":1000,"model":"PavoTube II 6C","transport":"nanlite-uart","manual":1,"private":"KEY"}';if(command==='MESH STATUS')reply='MESH {"bt":1,"paired":1,"slots":[{"on":1}],"tx":2,"tx_err":0,"rx":1}';if(command==='MESH SCAN ON')reply='OK:MESH_SCAN=1';if(command==='MESH SCAN LIST')reply='SCAN_COUNT 1\nSCAN_DEV 0 AA:BB:CC:DD:EE:FF rssi=-54 bearer=BLE-UART name=Private Lamp brand=nanlite model=PavoTube II 6C manual=0 radio=0000 pairable=1 proxy=0000 net=- ver=0-0:2 restore=0';if(command==='MESH SCAN OFF')reply='OK:MESH_SCAN=0';if(command==='MESH TEST LIST')reply='TEST_CAP 1\nTEST_SLOT 0 eligible=1 level=50 model=Ace 25c transport=sidus\nTEST_LIST_END';if(command==='MESH TEST PULSE 0'){window.serialPulseWrites.push(command);reply='TEST_RESULT slot=1 status=restore_failed original=70 reduced=35 restore=0\nTEST_RESULT slot=0 status=sent original=50 reduced=25 restore=1\nTEST_RESULT slot=0 status=restore_failed original=70 reduced=35 restore=0'};if(reply)controller.enqueue(new TextEncoder().encode(reply+'\n'))}})},async close(){}};serial.requestPort=async()=>port;
  Object.defineProperty(navigator,'serial',{configurable:true,value:serial});
 });
 await page.goto(process.env.TEST_URL||'http://127.0.0.1:8787');
 await page.locator('#choose').waitFor();
 assert.match(await page.locator('#browserNotice').innerText(),/Web Bluetooth/);
 await page.screenshot({path:'/tmp/ble-lighting-lab-desktop.png',fullPage:true});
 await page.locator('#choose').click();
 await page.waitForFunction(()=>document.querySelector('#bleStatus').textContent==='已连接');
 await page.locator('#brand').selectOption('Nanlite 南光');await page.locator('#series').selectOption('PavoTube');await page.locator('#fixtureModel').selectOption('PavoTube II 6C');assert.equal(await page.locator('#fixtureModel').inputValue(),'PavoTube II 6C');
 assert.match(await page.locator('#bleProtocol').innerText(),/UART/);
 assert.equal(await page.locator('#serviceCount').innerText(),'1');
 assert.match(await page.locator('#servicesBody').innerText(),/0003cdd1/);
 await page.locator('#disconnect').click();
 assert.match(await page.locator('#bleStatus').innerText(),/断开/);
 await page.evaluate(()=>window.mockName('Godox ML100Bi'));
 await page.locator('#choose').click();
 await page.waitForFunction(()=>document.querySelector('#bleStatus').textContent==='已连接');
 assert.equal(await page.evaluate(()=>window.uartRequests),0);
 assert.equal(await page.locator('#blePulse').isDisabled(),true);
 await page.locator('#disconnect').click();
 await page.evaluate(()=>window.mockName('fixture private example'));
 await page.locator('#choose').click();await page.waitForFunction(()=>document.querySelector('#bleStatus').textContent==='已连接');assert.match(await page.locator('#deepResult').innerText(),/50%/);assert.deepEqual(await page.evaluate(()=>window.pulseWrites),[]);await page.evaluate(()=>window.failNextDim=true);await page.locator('#blePulse').click();await page.waitForFunction(()=>document.querySelector('#blePulseResult').textContent.includes('发送失败或未确认'));assert.deepEqual(await page.evaluate(()=>window.pulseWrites),[25,50]);await page.locator('#blePulse').click();await page.waitForFunction(()=>document.querySelector('#blePulseResult').textContent.includes('回读均验证成功'));assert.deepEqual(await page.evaluate(()=>window.pulseWrites),[25,50,25,50]);await page.locator('#bleSeen').click();await page.locator('#disconnect').click();
 await page.locator('#serialTab').click();
 await page.locator('#serialConnect').click();
 await page.waitForFunction(()=>document.querySelector('#serialStatus').textContent==='USB 已打开');
 await page.waitForFunction(()=>document.querySelector('#fwPaired').textContent==='1 / 1');
 await page.waitForFunction(()=>document.querySelector('#fwCount').textContent.includes('1 台'),{},{timeout:10000});
 await page.waitForFunction(()=>document.querySelector('#scanStatus').textContent==='扫描已停止');
 assert.match(await page.locator('#scanBody').innerText(),/PavoTube II 6C/);assert.match(await page.locator('#scanBody').innerText(),/BLE-UART/);assert.equal(await page.locator('#fwTransport').innerText(),'nanlite-uart');assert.match(await page.locator('#fwModel').innerText(),/PavoTube II 6C/);
 await page.waitForFunction(()=>!document.querySelector('#pulseSlot').disabled);assert.deepEqual(await page.evaluate(()=>window.serialPulseWrites),[]);await page.locator('#pulseSlot').selectOption('0');await page.locator('#serialPulse').click();await page.waitForFunction(()=>document.querySelector('#serialPulseResult').textContent.includes('固件接受'));assert.deepEqual(await page.evaluate(()=>window.serialPulseWrites),['MESH TEST PULSE 0']);await page.locator('#serialSeen').click();await page.locator('#serialDisconnect').click();
 await page.waitForFunction(()=>document.querySelector('#serialStatus').textContent==='已断开');
 const downloadPromise=page.waitForEvent('download');await page.locator('#export').click();const download=await downloadPromise;const data=JSON.parse(await fs.readFile(await download.path(),'utf8'));assert.equal(data.browser_ble.protocol,'uart');assert.equal(data.diagnostic_mode,'deep');assert.equal(data.declared_model,'PavoTube II 6C');assert.deepEqual(data.browser_ble.declared_at_connect,{brand:'Nanlite 南光',model:'PavoTube II 6C'});assert.equal(data.browser_ble.probe_results.find(x=>x.kind==='uart_brightness').status,'ok');assert.equal(data.firmware_serial.mesh.paired,1);assert.equal(data.firmware_serial.scan_count,1);assert.equal(data.schema,3);assert.equal(data.browser_ble.control_test.status,'verified');assert.equal(data.browser_ble.control_test.visual,'yes');assert.equal(data.firmware_serial.control_test.status,'sent');assert.equal(data.firmware_serial.control_test.visual,'yes');assert.equal(data.firmware_serial.scan_devices[0].bearer,'BLE-UART');assert.equal(data.firmware_serial.state.transport,'nanlite-uart');const str=JSON.stringify(data);for(const s of ['AA:BB:CC:DD:EE:FF','fixture private example','test-id','Private Lamp'])assert(!str.includes(s));
 assert.equal(await page.locator('#upload').isDisabled(),true);
 let uploads=0;await page.route('**/api/reports',async route=>{uploads++;const posted=route.request().postDataJSON();assert.equal(posted.consent,true);assert.equal(posted.report.schema,3);assert.equal(posted.report.declared_model,'PavoTube II 6C');await route.fulfill({status:201,contentType:'application/json',body:JSON.stringify({ok:true,id:'11111111-1111-4111-8111-111111111111'})})});
 assert.equal(uploads,0);await page.locator('#uploadConsent').check();await page.locator('#upload').click();await page.waitForFunction(()=>document.querySelector('#uploadResult').textContent.includes('上传成功'));assert.equal(uploads,1);assert.equal(await page.locator('#uploadConsent').isChecked(),false);
 await page.locator('#bleTab').click();
 await page.locator('#choose').click();
 await page.waitForFunction(()=>document.querySelector('#bleStatus').textContent==='已连接');
 await page.evaluate(()=>window.manualOff=true);
 await page.locator('#blePulse').click();
 await page.waitForFunction(()=>document.querySelector('#blePulseResult').textContent.includes('未覆盖'));
 assert.deepEqual(await page.evaluate(()=>window.pulseWrites),[25,50,25,50,25]);
 await page.locator('#disconnect').click();
 await page.setViewportSize({width:390,height:844});await page.locator('#bleTab').click();await page.screenshot({path:'/tmp/ble-lighting-lab-mobile.png',fullPage:true});assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=window.innerWidth),true);
 assert.deepEqual(errors,[]);console.log('PASS: mock Web Bluetooth GATT connection, protocol classification, mock USB firmware status and scan, anonymized export, mobile layout, no page errors.');
 }finally{await browser.close()}
})().catch(e=>{console.error(e);process.exitCode=1});
