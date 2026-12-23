// Verify that opening a downloaded file works without network access.
const {chromium}=require("playwright");
const assert=require("node:assert/strict");
const {pathToFileURL}=require("node:url");
(async()=>{
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM});
 try{
   const page=await browser.newPage({offline:true});
   page.setDefaultTimeout(6000);
   const errors=[], network=[];
   page.on("pageerror",e=>errors.push(e.message));
   page.on("request",r=>{if(r.url().startsWith("http")) network.push(new URL(r.url()).hostname);});
   await page.goto(pathToFileURL(process.argv[2]).toString());
   await page.setInputFiles("#input",process.argv[3]);
   await page.waitForTimeout(500);
   assert.deepEqual(errors,[]);
   assert.equal(await page.locator("#npoints").textContent(),"44,425 / 44,425");
   assert.equal(await page.locator("#del").count(),0);
   await page.getByRole("button",{name:"T5",exact:true}).click();
   await page.click('[data-m="3"]');
   assert.equal(await page.textContent("#sounds"),"32,163 点");
   const [file]=await Promise.all([page.waitForEvent("download"),page.click("#csv")]);
   console.log("offline CSV",file.suggestedFilename());
   assert.deepEqual(network,[]);assert.deepEqual(errors,[]);
   console.log("PASS offline WMJ read, T5 filter, CSV, no HTTP, no delete");
   // Optional second input from the repeated FACE simulator.
   if (process.argv[4]) {
     await page.setInputFiles("#input",process.argv[4]);
     await page.waitForFunction(()=>document.querySelector("#ops").textContent.includes("第 2 轮"));
     const labels=await page.locator("#ops option").allTextContents();
     assert.ok(labels.length>=3);
     for (let i=1;i<labels.length;i++) assert.ok(labels[i].includes("第 "+i+" 轮 · FACE"),labels[i]);
     await page.selectOption("#ops","1");
     const [download]=await Promise.all([page.waitForEvent("download"),page.click("#csv")]);
     const csv=require("node:fs").readFileSync(await download.path(),"utf8").trim().split(/\r?\n/);
     assert.ok(csv.length>1 && csv[0].endsWith(",run,section"));
     assert.ok(csv.slice(1).every(line=>line.endsWith(",2,2")));
     assert.deepEqual(network,[]);assert.deepEqual(errors,[]);
     console.log("PASS repeated FACE",labels.length-1,"runs, run 2 CSV",csv.length-1,"points");
   }
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
