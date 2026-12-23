// Run with Node and Playwright. All requests here are intercepted on a reserved
// test origin. No delete test is permitted on the device.
const {chromium}=require('playwright');
const fs=require('fs'),path=require('path'),assert=require('assert/strict');
const sample=fs.readFileSync(process.argv[2]);
const out=process.argv[3];
const assets=path.resolve(__dirname,"../components/app_records");
const revision=[sample.length,sample.readUInt32LE(188),sample.readUInt32LE(sample.length-4)]
  .map(v=>v.toString(16).padStart(8,"0")).join("-");
const job={id:1,name:"翻面-示例.nc",example:true,frames:48254,points:44425,
  bytes:sample.length,rev:revision,sections:4};
const host="http://wmj.test";
const token="0".repeat(32);
const errors=[];
async function test(browser,phone) {
 const page=await browser.newPage({viewport:phone?{width:390,height:844}:{width:1450,height:1030},
     hasTouch:phone,isMobile:phone,acceptDownloads:true});
 page.setDefaultTimeout(5000);
 let deleted=false,requests=0,broken=false;
 page.on("pageerror",e=>errors.push(e.message));
 page.on("console",m=>{if(m.type()==="error") console.log("console",m.text().slice(0,175));});
 await page.route("**/*",async route=>{
   const req=route.request(), u=new URL(req.url()), h=req.headers();
   assert.equal(u.origin,host);
   const reply=(type,body)=>route.fulfill({contentType:type,body,headers:{
     "Content-Security-Policy":"default-src 'self'; object-src 'none'; base-uri 'none'; frame-ancestors 'none'; form-action 'none'; img-src 'self' data:"
   }});
   if(u.pathname==="/") return reply("text/html; charset=utf-8",fs.readFileSync(path.join(assets,"index.html")));
   if(u.pathname==="/view.js"||u.pathname==="/view.css")
     return reply(u.pathname.endsWith("css")?"text/css":"text/javascript",fs.readFileSync(path.join(assets,u.pathname)));
   if(u.pathname==="/access") {
     assert.equal(h["x-access-code"],"58217046");return reply("text/plain",token);
   }
   assert.equal(h["x-session"],token);
   if(u.pathname==="/api/jobs") return reply("application/json",JSON.stringify({jobs:deleted?[]:[job],free:107544,volume:117190,next:0}));
   if(u.pathname==="/api/file") {
     assert.equal(h["x-revision"],revision);
     assert.equal(h["x-job"],"1");
     if(req.method()==="DELETE") {
       assert.equal(h["x-confirm"],"00000001.wmj");deleted=true;return reply("text/plain","ok");
     }
     requests++;
     const bytes=Buffer.from(sample);
     if(broken) bytes[4500*192+24]^=1;
     return reply("application/octet-stream",bytes);
   }
   return route.abort();
 });
 await page.goto(host+(phone?"/#58217046":"/"));
 if(!phone) {await page.fill("#pin","5821 7046");await page.click("#enter");}
 await page.waitForSelector("#viewer:not([hidden]), #notice:not([hidden])");
 await page.waitForTimeout(300);
 assert.equal(page.url(),host+"/");
 console.log("view",await page.locator("#notice").textContent(),await page.locator("#integrity").textContent());
 assert.deepEqual(errors,[]);
 assert.equal(await page.locator("#npoints").textContent(),"44,425 / 44,425");
 assert.equal(await page.evaluate(()=>document.documentElement.scrollWidth<=innerWidth),true);
 assert.equal(await page.evaluate(()=>pick.some(p=>p>=0)),true);
 await page.screenshot({path:path.join(out,phone?"mobile.png":"desktop.png"),fullPage:true});
 for(const [tool,n,s] of [[2,738,29.4],[1,11175,59.6],[5,32361,19.1],[6,151,19.9]]) {
   await page.getByRole("button",{name:"T"+tool,exact:true}).click();
   await page.selectOption("#ops", {index:1});
   assert.equal(await page.evaluate(()=>visible.length),n);
   assert.equal(parseFloat(await page.textContent("#peak")),s);
   if(tool===5) {
     assert.equal(await page.textContent("#sounds"),"32,163 点");
     for (let m=1;m<=3;m++) await page.click('[data-m="'+m+'"]');
     await page.click("#range");await page.click("#plus");
     await page.click('[data-view="xy"]');await page.click('[data-view="iso"]');
     await page.waitForTimeout(150);
     const pt=await page.evaluate(()=>{
       const n=pick.findIndex((p,i)=>p>=0&&p!==choice&&i%canvas.width>100);
       return {x:(n%canvas.width)/ratio,y:Math.floor(n/canvas.width)/ratio};
     });
     const old=await page.textContent("#ordinal");
     await page.locator("#cloud").click({position:pt});
     assert.notEqual(await page.textContent("#ordinal"),old);
     await page.click("#next");
     await page.screenshot({path:path.join(out,phone?"phoneT5.png":"tool5.png"),fullPage:true});
     await page.click('[data-m="0"]');
   }
 }
 if(!phone) {
   const grab=async id=>{
     const [download]=await Promise.all([page.waitForEvent("download"),page.click(id)]);
     return fs.readFileSync(await download.path());
   };
   assert.ok((await grab("#raw")).equals(sample));
   assert.equal(requests,1);
   const csv=await grab("#csv");
   assert.equal(csv.toString().trim().split("\r\n").length,152);
   assert.equal(csv.toString().trim().split("\r\n")[1].split(",").length,110);
   broken=true;
   await page.click("#refresh");
   await page.waitForSelector("#notice:not([hidden])");
   assert.match(await page.textContent("#notice"),/仅读取/);
   assert.equal(await page.evaluate(()=>data.checked),4500);
   await page.click("#del");await page.click("#cancel");assert.equal(deleted,false);
   await page.click("#del");await page.click("#erase");await page.waitForSelector("#blank");
   assert.equal(deleted,true);
 }
 assert.deepEqual(errors,[]);
 console.log("PASS",phone?"mobile QR":"manual + downloads + mock deletion",requests);
 await page.close();
}
(async()=>{
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM});
 try {await test(browser,false);await test(browser,true);} finally {await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
