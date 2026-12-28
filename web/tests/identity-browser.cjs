/* Simulates only an authorized device: no real hardware or raw identity upload. */
const assert=require('node:assert/strict');
const fs=require('node:fs/promises');
const {chromium}=require(process.env.PLAYWRIGHT_PATH||'playwright');
(async()=>{
 const browser=await chromium.launch({headless:true,...(process.env.CHROME_BIN?{executablePath:process.env.CHROME_BIN}:{})});
 try{
  for(const scenario of ['candidate','reported','conflict','generic']){
   const page=await browser.newPage({acceptDownloads:true});const errors=[];page.on('pageerror',e=>errors.push(e.message));
   await page.addInitScript(scenario=>{
    const device=new EventTarget();device.name='SLCK Light';
    if(scenario!=='generic')device.watchAdvertisements=async ({signal})=>{
     const evt=new Event('advertisementreceived');
     const raw=new TextEncoder().encode((scenario==='conflict'?'400T5':'400U5')+'-ABCDEFabcd');
     Object.defineProperties(evt,{uuids:{value:['00001827-0000-1000-8000-00805f9b34fb']},serviceData:{value:new Map([['00001827-0000-1000-8000-00805f9b34fb',new DataView(raw.buffer)]])},manufacturerData:{value:new Map()}});
     const timer=setTimeout(()=>device.dispatchEvent(evt),10);signal.addEventListener('abort',()=>clearTimeout(timer));
    };
    const dis={async getCharacteristics(){return []},async getCharacteristic(uuid){
     const fields={0x2a24:'Ace 25c',0x2a29:'amaran',0x2a26:'v2.1.0'};
     if(!(uuid in fields))throw Error('unexpected field, would read private value');
     return {properties:{read:true},async readValue(){const b=new TextEncoder().encode(fields[uuid]);return new DataView(b.buffer)}};
    }};
    device.gatt={connected:false,async connect(){this.connected=true;return this},disconnect(){this.connected=false;device.dispatchEvent(new Event('gattserverdisconnected'))},async getPrimaryService(uuid){
     if(uuid.startsWith('00001828'))return {async getCharacteristics(){return []}};
     if(uuid.startsWith('0000180a')&&['reported','conflict'].includes(scenario))return dis;
     throw new DOMException('Not found','NotFoundError');
    }};
    Object.defineProperty(navigator,'bluetooth',{configurable:true,value:{async requestDevice(options){if(!options.optionalServices.some(x=>x.startsWith('0000180a')))throw Error('missing DIS permission');return device}}});
   },scenario);
   await page.goto(process.env.TEST_URL||'http://127.0.0.1:8794');
   await page.locator('#brand').selectOption('Amaran 艾蒙拉');await page.locator('#series').selectOption('Ace');await page.locator('#fixtureModel').selectOption('Ace 25x');
   await page.locator('#choose').click();await page.waitForFunction(()=>document.querySelector('#bleStatus').textContent==='已连接',{},{timeout:15000});
   assert.match(await page.locator('#declaredResult').innerText(),/Ace 25x/);
   assert.match(await page.locator('#bleProtocol').innerText(),/Mesh/);
   const label=await page.locator('#actualModel').innerText();
   if(scenario==='candidate'){assert.match(label,/Ace 25c.*广播候选/);assert.match(await page.locator('#advertisementResult').innerText(),/400U5/)}
   if(scenario==='reported'){assert.match(label,/Ace 25c.*设备自报/);assert.equal(await page.locator('#infoFirmware').innerText(),'v2.1.0')}
   if(scenario==='conflict')assert.match(label,/冲突/);
   if(scenario==='generic'){assert.match(label,/型号未确认/);assert.match(await page.locator('#advertisementResult').innerText(),/未提供广播监听/)}
   const downloading=page.waitForEvent('download');await page.locator('#export').click();const d=await downloading;const json=JSON.parse(await fs.readFile(await d.path(),'utf8'));
   assert.equal(json.declared_model,'Ace 25x');assert.equal(json.browser_ble.identity.status,({candidate:'candidate',reported:'device-reported',conflict:'conflict',generic:'brand-only'})[scenario]);
   assert.ok(!JSON.stringify(json).includes('ABCDEF'));assert.ok(!JSON.stringify(json).includes('SLCK Light'));assert.deepEqual(errors,[]);
   await page.close();
  }
  console.log('PASS: candidate, DIS report, source conflict, generic SLCK/unsupported API, private export.');
 }finally{await browser.close()}
})().catch(e=>{console.error(e);process.exitCode=1});
