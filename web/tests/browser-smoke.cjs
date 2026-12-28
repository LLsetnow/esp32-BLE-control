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
  mock.gatt={connected:false,async connect(){this.connected=true;return this},disconnect(){this.connected=false;mock.dispatchEvent(new Event('gattserverdisconnected'))},async getPrimaryService(id){if(id.startsWith('0003cdd0'))return {async getCharacteristics(){return [{uuid:'0003cdd1-0000-1000-8000-00805f9b0131',properties:{notify:true}},{uuid:'0003cdd2-0000-1000-8000-00805f9b0131',properties:{write:true}}]}};throw new DOMException('Not found','NotFoundError')}};
  Object.defineProperty(navigator,'bluetooth',{configurable:true,value:{async requestDevice(){return mock}}});
  const serial=new EventTarget();let controller;const port={async open(){port.readable=new ReadableStream({start(c){controller=c}});port.writable=new WritableStream({write(chunk){const command=new TextDecoder().decode(chunk).trim();let reply='';if(command==='STATE')reply='STATE {"frames":31,"psram_kb":1000,"private":"KEY"}';if(command==='MESH STATUS')reply='MESH {"bt":1,"paired":1,"slots":[{"on":1}],"tx":2,"tx_err":0,"rx":1}';if(command==='MESH SCAN ON')reply='OK:MESH_SCAN=1';if(command==='MESH SCAN LIST')reply='SCAN_COUNT 1\nSCAN_DEV 0 AA:BB:CC:DD:EE:FF rssi=-54 bearer=PB-GATT name=Private Lamp brand=nanlite model=PavoTube II 6C manual=0 radio=0000 pairable=1 proxy=0000 net=- ver=0-0:2 restore=0';if(command==='MESH SCAN OFF')reply='OK:MESH_SCAN=0';if(reply)controller.enqueue(new TextEncoder().encode(reply+'\n'))}})},async close(){}};serial.requestPort=async()=>port;
  Object.defineProperty(navigator,'serial',{configurable:true,value:serial});
 });
 await page.goto(process.env.TEST_URL||'http://127.0.0.1:8787');
 await page.locator('#choose').waitFor();
 assert.match(await page.locator('#browserNotice').innerText(),/Web Bluetooth/);
 await page.screenshot({path:'/tmp/ble-lighting-lab-desktop.png',fullPage:true});
 await page.locator('#choose').click();
 await page.waitForFunction(()=>document.querySelector('#bleStatus').textContent==='已连接');
 assert.match(await page.locator('#bleProtocol').innerText(),/UART/);
 assert.equal(await page.locator('#serviceCount').innerText(),'1');
 assert.match(await page.locator('#servicesBody').innerText(),/0003cdd1/);
 await page.locator('#disconnect').click();
 assert.match(await page.locator('#bleStatus').innerText(),/断开/);
 await page.locator('#serialTab').click();
 await page.locator('#serialConnect').click();
 await page.waitForFunction(()=>document.querySelector('#serialStatus').textContent==='USB 已打开');
 await page.locator('#serialState').click();
 await page.locator('#serialMesh').click();
 await page.waitForFunction(()=>document.querySelector('#fwPaired').textContent==='1 / 1');
 await page.locator('#serialScan').click();
 await page.waitForFunction(()=>document.querySelector('#fwCount').textContent.includes('1 台'),{},{timeout:10000});
 await page.waitForFunction(()=>document.querySelector('#scanStatus').textContent==='扫描已停止');
 assert.match(await page.locator('#scanBody').innerText(),/PavoTube II 6C/);
 await page.locator('#serialDisconnect').click();
 await page.waitForFunction(()=>document.querySelector('#serialStatus').textContent==='已断开');
 const downloadPromise=page.waitForEvent('download');await page.locator('#export').click();const download=await downloadPromise;const data=JSON.parse(await fs.readFile(await download.path(),'utf8'));assert.equal(data.browser_ble.protocol,'uart');assert.equal(data.firmware_serial.mesh.paired,1);assert.equal(data.firmware_serial.scan_count,1);const str=JSON.stringify(data);for(const s of ['AA:BB:CC:DD:EE:FF','fixture private example','test-id','Private Lamp','PavoTube II 6C'])assert(!str.includes(s));
 await page.setViewportSize({width:390,height:844});await page.locator('#bleTab').click();await page.screenshot({path:'/tmp/ble-lighting-lab-mobile.png',fullPage:true});assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=window.innerWidth),true);
 assert.deepEqual(errors,[]);console.log('PASS: mock Web Bluetooth GATT connection, protocol classification, mock USB firmware status and scan, anonymized export, mobile layout, no page errors.');
 }finally{await browser.close()}
})().catch(e=>{console.error(e);process.exitCode=1});
