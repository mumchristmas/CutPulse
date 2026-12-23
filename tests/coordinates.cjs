// Node 22+ and Playwright. All fixtures are synthetic unless a local #09
// is explicitly passed for the optional, offline-only compatibility check.
const {chromium}=require("playwright");
const {crc32}=require("node:zlib");
const assert=require("node:assert/strict");
const {readFileSync}=require("node:fs");
const {resolve}=require("node:path");
const {pathToFileURL}=require("node:url");
const root=resolve(__dirname,"..");
function record(type,fill) {
  const b=Buffer.alloc(192);
  b.writeUInt32LE(0x314a4d57+type);
  fill(b);
  b.writeUInt32LE(crc32(b.subarray(0,188)),188);
  return b;
}
const header=bit=>record(0,b=>{b.writeUInt32LE(9,4);b[80]=bit;});
const end=(n,points=0,parts=0)=>record(4,b=>{
  b.writeUInt32LE(parts,4);b.writeUInt32LE(n,8);b.writeUInt32LE(points,12);
});
function frame({flags=4,tool=33,status=1,line=0,rpm=0,feed=60,x=-1234,bAxis=0,cAxis=-12345}={}) {
  return record(2,b=>{
    b.writeInt32LE(87000,4);b.writeUInt16LE(feed,16);b.writeInt16LE(-32768,20);
    b.writeUInt32LE(line,124);b.writeUInt32LE(rpm,128);b.writeInt32LE(x,132);
    b.writeInt32LE(90000,144);b.writeInt32LE(bAxis,148);b.writeInt32LE(cAxis,152);b.writeUInt16LE(tool,182);
    b[186]=status;b[187]=flags;
  });
}
const section=(tag,tool,name,n)=>record(tag,b=>{
  b.writeUInt32LE(n,12);b.writeUInt32LE(tool,20);b.write(name,32);b.writeUInt32LE(1,96);
});
const legacy=[frame(),frame({status:0}),frame({tool:2}),frame({line:1}),
  frame({rpm:1}),frame({feed:0}),frame({flags:6,x:1300})];
const old=Buffer.concat([header(0),...legacy,end(7)]);
const probe=section(1,33,"测头轨迹",0), hand=section(1,0,"手动移动",0);
const mixed=Buffer.concat([header(1),probe,
  frame({flags:1,line:7}),frame({flags:9}),frame({flags:8}),hand,
  frame({flags:9,status:0,tool:0,feed:0,rpm:8000,line:33}),
  section(3,33,"测头轨迹",2),section(3,0,"手动移动",1),end(4,3,2)]);

(async()=>{
 const browser=await chromium.launch({headless:true,executablePath:process.env.CHROMIUM});
 try {
  const page=await browser.newPage({offline:true,locale:"zh-CN"});
  page.setDefaultTimeout(6000);
  const errors=[];
  page.on("pageerror",e=>errors.push(e.message));
  page.on("request",r=>{if(!r.url().startsWith("file:"))errors.push(r.url());});
  await page.goto(pathToFileURL(resolve(root,"WMJ-离线查看器.html")).href);
  async function open(buffer) {
    await page.setInputFiles("#input",{name:"sample.wmj",mimeType:"application/octet-stream",buffer});
    await page.waitForFunction(()=>!document.getElementById("input").disabled);
  }
  async function csv() {
    const [file]=await Promise.all([page.waitForEvent("download"),page.click("#csv")]);
    return readFileSync(await file.path(),"utf8").trim().split(/\r?\n/).map(s=>s.split(","));
  }
  await open(old);
  assert.match(await page.textContent("#notice"),/推断/);
  assert.equal(await page.textContent("#npoints"),"2 / 2");
  const [cols,a,b]=await csv();
  assert.equal(cols[4],"mcs_x_mm");
  assert.equal(a[4],"-1.234");assert.equal(b[4],"1.3");
  assert.equal(b[13],"1");assert.deepEqual(b.slice(-5),["90","-12.345","1","6","1"]);
  const bad=Buffer.from(old);bad[2*192+10]^=1;
  await open(bad);
  assert.match(await page.textContent("#notice"),/不完整/);
  assert.equal(await page.textContent("#npoints"),"1 / 1");
  for(const bytes of [
    Buffer.concat([header(1),...legacy,end(7)]),
    Buffer.concat([header(0),probe,...legacy,section(3,33,"测头轨迹",0),end(7,0,1)]),
    Buffer.concat([header(0),...legacy,frame({flags:1})])
  ]) {
    await open(bytes);
    assert.equal(await page.isVisible("#record"),false);
  }
  const jog=(x,opts={})=>frame({tool:0,status:0,feed:0,x,...opts});
  const moves=[jog(0),jog(0,{bAxis:100}),jog(0,{cAxis:400}),jog(10,{flags:2}),
    jog(20,{line:1}),jog(30),jog(40,{tool:5}),jog(41,{tool:5}),
    jog(50),jog(51,{rpm:9000})];
  await open(Buffer.concat([header(0),...moves,end(moves.length)]));
  assert.equal(await page.textContent("#npoints"),"3 / 3");
  assert.equal(await page.locator("#ops option").count(),4);
  assert.deepEqual((await csv()).slice(1).map(r=>r[4]),["0","0.041","0.051"]);
  await open(mixed);
  assert.doesNotMatch(await page.textContent("#notice"),/不完整|推断/);
  assert.equal(await page.textContent("#npoints"),"1 / 1");
  const [wcs,row]=await csv();
  assert.equal(wcs.length,112);assert.equal(wcs[4],"x_mm");assert.equal(row[4],"87");
  await page.getByRole("button",{name:"机械坐标 MCS"}).click();
  assert.equal(await page.textContent("#npoints"),"2 / 2");
  await page.selectOption("#ops","1");
  assert.match(await page.textContent("#opName"),/手动移动/);
  const selected=await csv();
  assert.equal(selected.length,2);
  assert.equal(selected[1][2],"0");assert.equal(selected[1][7],"0");
  assert.deepEqual(selected[1].slice(-7),["90","-12.345","0","9","0","1","2"]);
  await page.getByRole("button",{name:"工件坐标 WCS"}).click();
  assert.deepEqual(await csv(),[wcs,row]);
  if(process.argv[2]) {
    await open(readFileSync(process.argv[2]));
    assert.equal(await page.textContent("#npoints"),"413 / 413");
    assert.match(await page.textContent("#notice"),/推断/);
    assert.match(await page.textContent("#integrity"),/590 条记录通过 CRC/);
    assert.equal((await csv()).length,414);
    console.log("PASS local #09");
  }
  assert.deepEqual(errors,[]);
  console.log("PASS old motion, marker, CRC prefix, mixed WCS/MCS, hand motion and CSV");
 }finally{await browser.close();}
})().catch(e=>{console.error(e);process.exitCode=1;});
