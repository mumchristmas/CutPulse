"use strict";
// WMJ1 is an immutable stream of 192-byte records, little endian.
// Validate the on-disk counts before deriving any legacy display points.
const stride = 192, HEAD = 0x314a4d57;
const table = Uint32Array.from({length:256}, (_,i) => {
  for (let k=0;k<8;k++) i=(i>>>1)^((i&1)?0xedb88320:0);
  return i;
});
function parse(buffer, id) {
  const v = new DataView(buffer), a = new Uint8Array(buffer), dec = new TextDecoder();
  const u32 = i=>v.getUint32(i,true), i32=i=>v.getInt32(i,true);
  const u16 = i=>v.getUint16(i,true), i16=i=>v.getInt16(i,true);
  const name = i=>dec.decode(a.subarray(i,i+64)).split("\0")[0];
  function valid(i) {
    let c = -1;
    for (let j=i;j<i+188;j++) c = (c>>>8)^table[(c^a[j])&255];
    return (~c>>>0) === u32(i+188);
  }
  if (a.length<stride || !valid(0) || u32(0)!==HEAD || u32(4)!==id)
    throw Error("文件头校验失败，已停止预览。可下载原始文件检查。");
  const rows = Math.floor(a.length/stride);
  const offsets = new Uint32Array(rows), parts = [], section = new Uint32Array(rows);
  let mcs=0, sawPlot=false;
  let count=0, frames=0, indices=0, end=false, partial=false, loss=0, gap=0, checked=1;
  for (let i=stride;i+stride<=a.length;i+=stride) {
    if (!valid(i)) break;
    const kind=u32(i)-HEAD;
    if (kind===1 && !indices) {
      parts.push({start:count, n:0, mcs:0, tool:u32(i+20), ref:u32(i+16),
                  opLine:u32(i+24), run:u32(i+96), program:name(i+100),
                  name:name(i+32)||("L"+u32(i+28))});
    } else if (kind===2 && !indices) {
      const flags=a[i+187], op=parts[parts.length-1];
      if (flags&1) {
        sawPlot=true;
        if (!op || u16(i+182)!==op.tool) break;
        section[count]=parts.length-1;
        offsets[count++]=i;
        op.n++;
        if (flags&8) {op.mcs++;mcs++;}
      }
      if (flags&2) gap++;
      frames++;
    } else if (kind===3) {
      const op=parts[indices];
      if (!op || op.tool!==u32(i+20) || op.n!==u32(i+12) || op.ref!==u32(i+16)) break;
      indices++;
    } else if (kind===4 && i+stride===a.length) {
      end=indices===parts.length && u32(i+4)===indices && u32(i+8)===frames &&
          u32(i+12)===count;
      loss=u32(i+16);
      partial=!!u32(i+24) || loss>0;
    } else break;
    checked++;
  }
  // HEAD byte 80 bit 0 marks files whose writer decides all plot eligibility.
  // Older sectionless jobs retained motion in ordinary frames. Reuse the
  // index arrays. Never compare positions across a gap or a tool change.
  const plotCount=count;
  if (!(a[80]&1) && !parts.length && !sawPlot) {
    let previous=0, group=null;
    const axes=[132,136,140,144,152]; // MCS XYZAC only
    for (let i=stride;i<checked*stride;i+=stride) {
      if (u32(i)!==HEAD+2) break;
      const tool=u16(i+182), state=a[i+186], line=u32(i+124);
      if (previous && u16(previous+182)!==tool) {previous=0;group=null;}
      const probe=state===1 && tool===33 && !line && !u32(i+128) && u16(i+16)>0;
      const manual=previous && !state && !line && !(a[i+187]&2) &&
        !a[previous+186] && !u32(previous+124) &&
        axes.some(k=>i32(i+k)!==i32(previous+k));
      previous=i;
      if (!probe && !manual) continue;
      if (!group) {
        group={start:count,n:0,mcs:0,tool,ref:0,opLine:"",run:0,name:"机械运动（旧档推断）"};
        parts.push(group);
      }
      section[count]=parts.length-1;
      offsets[count++]=i;
      group.mcs++;group.n++;
    }
    mcs=count;
  }
  const inferred=count!==plotCount;
  const isMCS=i=>inferred || !!(a[i+187]&8);
  const xyz=(i,k)=>i32(i+(isMCS(i)?132:4)+4*k)/1000;
  function metric(i,m) {
    if (m===0) return i16(i+18)===-32768?NaN:i16(i+18)/10;
    if (m===1) return u16(i+16);
    if (i16(i+20)===-32768) return NaN;
    if (m===2) return i16(i+20)/10;
    return u16(i+22)||NaN;
  }
  // Archived WMJ1 sections from 1.6 have all-zero reserved bytes.
  const repeated=parts.some(p=>p.run>1);
  for (const op of parts) {
    if (op.program && op.program!==name(16)) op.name=op.program+" / "+op.name;
    if (repeated && op.run) op.name="第 "+op.run+" 轮 · "+op.name;
  }
  return {a,offsets,section,parts,frames,count,loss,gap,checked,partial,end,
          plotCount,mcs,inferred,isMCS,machine:mcs>0 && mcs===count,
          xyz,metric,u16,u32,i16,i32,start:u32(8)};
}

function coordinateWarnings(d,messages) {
  if (d.inferred) messages.push("旧记录 · 根据采样推断机械运动，无法确认测头触发点或实际切削。");
  else if (d.mcs && d.mcs<d.count) messages.push("工件坐标和机械坐标分开显示，可切换查看。");
  if (new Set(d.parts.filter(p=>p.n>p.mcs).map(p=>p.ref)).size>1)
    messages.push("含多个工件坐标系，建议分工序查看。");
}

const $ = id=>document.getElementById(id);
const set=(id,s)=>$(id).textContent=s;
const fmt=n=>n.toLocaleString("en-US"), size=n=>(n/1048576).toFixed(2)+" MiB";
const fileName=j=>String(j.id).padStart(8,"0")+".wmj";
const tell=s=>{set("notice",s);$("notice").hidden=!s;};
const clear=e=>e.replaceChildren();
const units=["%","mm/min","dBFS","Hz"];
const titles=["主轴负载","进给","声强","主峰频率"];
let session="", next=0, jobs=[], current=null, data=null, raw=null;
let loading=false, pending=null, lastUse=0, cut=-1, mode=0, enhance=true;
let visible=new Uint32Array(), choice=-1;
let startCode=/^#(\d{8})$/.exec(location.hash);
if (location.hash) history.replaceState(null,"",location.pathname);
function status(connected) {
  $("state").classList.toggle("connected",connected);
  set("state",connected ? "设备已连接" : "局域网访问");
  $("app").hidden=$("logout").hidden=!connected;
  $("gate").hidden=connected;
}
function exit(message="") {
  session=""; current=data=raw=null; jobs=[]; pending=null; next=0;
  visible=new Uint32Array(); choice=-1;
  $("confirm").close();
  $("record").hidden=$("viewer").hidden=true;
  clear($("jobs")); clear($("tools")); clear($("ops"));
  $("pin").value="";
  status(false);
  set("loginError",message);
}
async function request(path,method="GET",headers={}) {
  let r;
  try {
    r=await fetch(path,{method,headers:session?{"X-Session":session,...headers}:headers,
                         cache:"no-store",credentials:"omit",redirect:"error"});
  } catch(e) {
    throw Error("无法连接设备。请检查 Wi-Fi 和网页访问状态，再刷新。");
  }
  if (!r.ok) {
    if (path!=="/access" && (r.status===401 || r.status===403))
      exit("访问已过期，请在设备上重新开启网页访问。");
    throw Error(({401:"访问码错误或已过期。",403:"网页访问已关闭。",404:"文件已不存在，请刷新。",
      409:"正在采集或设备正在回看该记录，请稍后刷新。",
      412:"文件已变动，请刷新列表后重新选择。",429:"尝试次数过多，请稍等 60 秒。",
      503:"板载存储暂不可用，请检查设备。"})[r.status]||"请求失败，请刷新重试。");
  }
  lastUse=Date.now();
  return r;
}
async function login(pin) {
  if (!/^\d{8}$/.test(pin)) return set("loginError","请填写 8 位数字。");
  $("enter").disabled=true;
  try {
    session=await (await request("/access","POST",{"X-Access-Code":pin})).text();
    $("pin").value="";
    status(true);
    await catalog(false);
  } catch(e) { set("loginError",e.message); }
  finally { $("enter").disabled=false; }
}
$("login").onsubmit=e=>{e.preventDefault(); login($("pin").value.replace(/\s/g,""));};
$("logout").onclick=()=>exit();
function busy(b) {
  loading=b;
  for (const k of ["logout","del","refresh","more","raw","csv","erase"])
    $(k).disabled=b;
  for (const e of $("jobs").children) e.disabled=b;
  $("csv").disabled=b||!visible.length;
  $("raw").disabled=b||!current;
}
function button(label,fn,sel=false) {
  const b=document.createElement("button");
  b.textContent=label; b.onclick=fn; b.classList.toggle("selected",sel);
  b.setAttribute("aria-pressed",String(sel));return b;
}
function showList() {
  clear($("jobs"));
  for (const j of jobs) {
    const b=button("",()=>openJob(j),current===j);
    for (const [tag,text] of [
      ["small","#"+fileName(j).slice(0,8)+(j.example?"  ·  历史样本":"")+(j.partial?"  ·  不完整":"")],
      ["strong",j.name||fileName(j)],
      ["small",(j.points?fmt(j.points)+" 点  ·  ":"")+size(j.bytes)]]) {
      const el=document.createElement(tag);
      el.textContent=text;b.append(el);
    }
    $("jobs").append(b);
  }
  $("more").hidden=!next;
}
function resetJob() {
  current=data=raw=null; choice=-1; visible=new Uint32Array();
  $("record").hidden=$("viewer").hidden=true;
  $("blank").hidden=false;
}
async function catalog(append,auto=true) {
  if (loading || !session) return;
  let pick=null;
  busy(true);tell("");
  if (!append) {
    resetJob(); jobs=[]; next=0; showList();
    set("blank","正在读取板载目录…");set("skipped","");
  }
  try {
    const page=await (await request("/api/jobs","GET",{"X-Before":String(next)})).json();
    jobs.push(...page.jobs); next=page.next;
    $("storage").value=page.volume?1-page.free/page.volume:0;
    set("space","可用 "+size(page.free*1024)+" / "+Math.round(page.volume/1024)+" MiB");
    if (page.skipped) set("skipped","有无法识别的文件，已跳过。");
    showList();
    if (!current) {
      set("blank",jobs.length?"请选择板载记录。":"暂无可查看的记录。");
      if (auto && jobs.length) pick=jobs[0];
    }
  } catch(e) {
    tell(e.message);set("blank","点击「刷新」重新读取。");
  } finally {busy(false);}
  if (pick) await openJob(pick);
}
$("more").onclick=()=>catalog(true,false);
$("refresh").onclick=()=>catalog(false);
function fileHeaders(j) {return {"X-Job":String(j.id),"X-Revision":j.rev};}
async function loadRaw(j) {
  const r=await request("/api/file","GET",fileHeaders(j));
  const bytes=new Uint8Array(j.bytes);
  let n=0;
  const stream=r.body.getReader();
  try {
    for (;;) {
      const chunk=await stream.read();
      if (chunk.done) break;
      bytes.set(chunk.value,n);
      n+=chunk.value.byteLength;
      $("progress").value=n/j.bytes;
      set("transfer","读取记录　"+size(n)+" / "+size(j.bytes));
    }
  } catch(e) {
    throw Error("传输中断。请在加工结束或网络恢复后重新选择记录。");
  }
  if (n!==j.bytes) throw Error("文件长度不符，请重新读取。");
  return bytes.buffer;
}
async function openJob(j) {
  if (loading) return;
  resetJob(); current=j; showList();busy(true);tell("");
  $("blank").hidden=true;$("record").hidden=false;
  set("title",j.name||fileName(j));
  set("file",fileName(j)+"  /  "+size(j.bytes));
  $("loading").hidden=false;$("progress").value=0;
  set("transfer","正在从设备读取…");
  try {
    raw=await loadRaw(j);
    data=parse(raw,j.id);
    const warnings=[];
    if (!data.end) warnings.push("文件尾或记录校验不完整，仅读取连续通过校验的部分。");
    else if (data.partial) warnings.push("任务未完整结束或存在丢帧。");
    coordinateWarnings(data,warnings);
    if (!data.count) warnings.push("没有可绘制的刀尖点，可下载原始文件。");
    tell(warnings.join(" "));
    if (!data.count) return;
    set("integrity",fmt(data.frames)+" 帧  ·  "+(data.inferred?0:data.parts.length)+" 道工序  ·  "+
        fmt(data.checked)+" 条记录通过 CRC 校验  ·  "+data.gap+" 个间断标记  ·  "+
        (data.end?"丢帧 "+data.loss:"尾部未确认")+"  ·  坐标单位 mm");
    $("viewer").hidden=false;
    chooseTool(-1);
  } catch(e) {tell(e.message);}
  finally { $("loading").hidden=true;busy(false); }
}
function save(blob,name) {
  const a=document.createElement("a"), url=URL.createObjectURL(blob);
  a.href=url;a.download=name;document.body.append(a);a.click();a.remove();
  setTimeout(()=>URL.revokeObjectURL(url),60000);
}
$("raw").onclick=async()=>{
  if (!raw) await openJob(current);
  if (raw) save(new Blob([raw],{type:"application/octet-stream"}),fileName(current));
};
$("del").onclick=()=>{
  if (!current || loading) return;
  pending=current;
  set("which",(pending.name||"加工记录")+" · "+fileName(pending)+" · "+size(pending.bytes));
  $("confirm").showModal();
};
$("cancel").onclick=()=>{$("confirm").close();pending=null;};
$("erase").onclick=async()=>{
  const job=pending;pending=null;
  if (!job || job!==current || loading) return;
  $("confirm").close();busy(true);
  try {
    const r=await request("/api/file","DELETE",{...fileHeaders(job),"X-Confirm":fileName(job)});
    if (await r.text()!=="ok") throw Error("删除结果未确认，请刷新。");
  } catch(e) {
    busy(false);tell(e.message);return;
  }
  busy(false);await catalog(false,false);
};
$("csv").onclick=()=>{
  const d=data;
  const cols=["ms","line","tool","operation_line","x_mm","y_mm","z_mm","feed_mm_min","S_pct",
              "rms_dBFS","peak_Hz","rpm","rtt_ms","gap"];
  if (d.machine) cols.splice(4,3,"mcs_x_mm","mcs_y_mm","mcs_z_mm");
  const runs=d.parts.some(p=>p.run);
  for (let k=0;k<96;k++) cols.push("band_"+k+"_dBFS");
  if (d.machine) cols.push("mcs_a_deg","mcs_c_deg","status","flags","inferred");
  if (runs) cols.push("run","section");
  const chunks=["\ufeff"+cols.join(",")+"\r\n"];
  let text="";
  for (const idx of visible) {
    const i=d.offsets[idx], op=d.parts[d.section[idx]];
    const vals=[d.u32(i+120),d.u32(i+124),op.tool,op.opLine,
      d.xyz(i,0),d.xyz(i,1),d.xyz(i,2),d.metric(i,1),d.metric(i,0),
      d.metric(i,2),d.metric(i,3),d.u32(i+128),d.u16(i+184),+(!!(d.a[i+187]&2))];
    const audio=Number.isFinite(vals[9]);
    for (let k=0;k<96;k++) vals.push(audio?d.a[i+24+k]-96:"");
    if (d.machine) vals.push(d.i32(i+144)/1000,d.i32(i+152)/1000,d.a[i+186],d.a[i+187],+d.inferred);
    if (runs) vals.push(op.run,d.section[idx]+1);
    text+=vals.map(x=>Number.isNaN(x)?"":x).join(",")+"\r\n";
    if (text.length>256000) { chunks.push(text);text=""; }
  }
  chunks.push(text);
  const suffix=$("ops").value!=="-1"?"-op"+(Number($("ops").value)+1):cut<0?"-all":"-T"+cut;
  save(new Blob(chunks,{type:"text/csv;charset=utf-8"}),fileName(current).slice(0,8)+(d.machine?"-mcs":"")+suffix+".csv");
};
// Idle tabs send nothing. Only interaction on the viewer extends the lease.
function activity() {
  if (!session || loading || Date.now()-lastUse<60000) return;
  lastUse=Date.now();
  request("/api/touch","POST").then(r=>r.text()).catch(e=>tell(e.message));
}
for (const event of ["pointerdown","keydown","wheel"])
  document.addEventListener(event,activity,{passive:true});

function chooseTool(tool) {
  cut=tool;clear($("tools"));clear($("ops"));
  const machine=data.machine;
  if (data.mcs) {
    for (const m of data.mcs===data.count?[true]:[false,true]) {
      $("tools").append(button(m?"机械坐标 MCS":"工件坐标 WCS",()=>{
        data.machine=m;chooseTool(-1);
      },m===machine));
    }
  }
  const groups=data.parts.map((p,i)=>({...p,i,n:machine?p.mcs:p.n-p.mcs})).filter(p=>p.n);
  const tools=[...new Set(groups.map(p=>p.tool))];
  const toolLabel=t=>t?"T"+t:"刀号未知";
  for (const t of [-1,...tools]) {
    $("tools").append(button(t<0?"全部刀具":toolLabel(t),()=>chooseTool(t),t===cut));
  }
  const options=groups.filter(p=>tool<0||p.tool===tool);
  const all=machine?"全部轨迹  ·  "+options.length+" 段":"全部工序  ·  "+options.length+" 道";
  $("ops").add(new Option(all,"-1"));
  for (const p of options) {
    const opt=new Option(toolLabel(p.tool)+"　"+p.name+"  ·  "+fmt(p.n)+" 点",String(p.i));
    $("ops").add(opt);
  }
  filter();
}
$("ops").onchange=filter;
function stat(id,value,unit) {
  const label=document.createElement("span");
  label.textContent=" "+unit;set(id,value);$(id).append(label);
}
let xyz,colors,center,limits;
function filter() {
  const d=data, op=Number($("ops").value);
  const total=d.machine?d.mcs:d.count-d.mcs;
  const selected=new Uint32Array(total);
  let n=0, audio=0, maxS=-Infinity, maxF=0;
  choice=0;
  const lo=[Infinity,Infinity,Infinity], hi=lo.map(x=>-x);
  xyz=new Float32Array(3*total);
  for (let idx=0;idx<d.count;idx++) {
    const p=d.parts[d.section[idx]];
    if ((cut>=0 && p.tool!==cut)||(op>=0 && d.section[idx]!==op)) continue;
    const i=d.offsets[idx];
    if (d.isMCS(i)!==d.machine) continue;
    selected[n]=idx;
    const s=d.metric(i,0);
    if (s>maxS) {maxS=s;choice=n;}
    maxF=Math.max(maxF,d.metric(i,1));
    if (Number.isFinite(d.metric(i,2))) audio++;
    for (let k=0;k<3;k++) {
      const x=d.xyz(i,k);
      xyz[n*3+k]=x;lo[k]=Math.min(lo[k],x);hi[k]=Math.max(hi[k],x);
    }
    n++;
  }
  visible=selected.subarray(0,n);
  if (!n) {tell("该刀具没有已校验的点。");return;}
  limits=[lo,hi];center=lo.map((v,i)=>(v+hi[i])/2);
  stat("npoints",fmt(n),"/ "+fmt(total));
  stat("peak",Number.isFinite(maxS)?maxS.toFixed(1):"—","%");
  stat("feed",fmt(maxF),"mm/min");
  stat("sounds",fmt(audio),"点");
  colorize();reset("iso");inspect(choice);
}
const stops=[0x5467ed,0x3495ff,0x10d8ce,0x92e167,0xffcf50,0xff6549];
const palette=Uint32Array.from({length:256},(_,i)=>{
  const t=i/51, k=Math.min(4,Math.floor(t)), w=t-k;
  const ch=b=>Math.round((1-w)*((stops[k]>>b)&255)+w*((stops[k+1]>>b)&255));
  return (0xff000000 | ch(0)<<16 | ch(8)<<8 | ch(16))>>>0;
});
function colorize() {
  const n=visible.length;
  const vals=new Float32Array(n), levels=new Float32Array(n);
  let count=0;
  for (let j=0;j<n;j++) {
    const v=data.metric(data.offsets[visible[j]],mode);
    vals[j]=v;
    if (Number.isFinite(v)) levels[count++]=v;
  }
  levels.subarray(0,count).sort();
  const fullMin=levels[0], fullMax=levels[count-1];
  let lo=levels[enhance?Math.floor(count*.02):0];
  let hi=levels[enhance?Math.floor((count-1)*.99):count-1];
  if (!(hi>lo)) {lo=fullMin;hi=fullMax;}
  colors=Uint32Array.from(vals,x=>!Number.isFinite(x)?0xff796754:
    palette[hi>lo?Math.max(0,Math.min(255,Math.round((x-lo)*255/(hi-lo)))):128]);
  set("units",titles[mode]+"  "+units[mode]);
  set("range",enhance?"增强对比":"全范围");
  $("range").title=enhance?"2% 至 99% 分位数，点击显示全范围":"最小至最大，点击增强对比";
  clear($("ticks"));
  for (let k=0;k<3;k++) {
    const el=document.createElement("span");
    const v=lo+(hi-lo)*k/2, digits=mode===1||mode===3?0:1;
    const prefix=k===0&&lo>fullMin?"≤":k===2&&hi<fullMax?"≥":"";
    el.textContent=count?prefix+v.toFixed(digits):"—";
    $("ticks").append(el);
  }
  redraw();
}
for (const b of $("metrics").children) b.onclick=()=>{
  mode=Number(b.dataset.m);
  for (const o of $("metrics").children) o.classList.toggle("selected",o===b);
  colorize();
};
$("range").onclick=()=>{enhance=!enhance;colorize();};

// Orthographic projection with a per-pixel depth and picking buffer.
// Every visible sample is evaluated on each draw, including overlaps.
// No geometry simplification, point budget, connecting lines or fake samples.
const canvas=$("cloud"), ctx=canvas.getContext("2d");
const layer=document.createElement("canvas"), ink=layer.getContext("2d");
let angle,elevation,zoom,dx,dy,fit,span,grid;
let pixels,pick,depth,raster,ratio=1,queued=false,selectedXY;
function redraw() {
  if (queued) return;
  queued=true;
  requestAnimationFrame(()=>{
    queued=false;
    if (data && visible.length && canvas.clientWidth) draw();
  });
}
function reset(view) {
  [angle,elevation]=({iso:[-.40,.77],xy:[0,Math.PI/2],xz:[0,0],yz:[-Math.PI/2,0]})[view];
  zoom=1;dx=dy=0;
  const ext=limits[1].map((x,k)=>x-limits[0][k]);
  span=Math.max(.01,...ext);
  const g=Math.pow(10,Math.floor(Math.log10(span/8)));
  grid=g*[1,2,5,10].find(a=>a*g>=span/12);
  const a=Math.abs(Math.cos(angle)), b=Math.abs(Math.sin(angle));
  const w=a*ext[0]+b*ext[1], h=(b*ext[0]+a*ext[1])*Math.sin(elevation)+Math.cos(elevation)*ext[2];
  fit=[Math.max(w,.08*span),Math.max(h,.08*span)];
  redraw();
}
for (const b of document.querySelectorAll("[data-view]"))
  b.onclick=()=>reset(b.dataset.view);
function draw() {
  ratio=Math.min(devicePixelRatio||1,2,Math.sqrt(3000000/(canvas.clientWidth*canvas.clientHeight)));
  const W=Math.max(1,Math.round(canvas.clientWidth*ratio)), H=Math.max(1,Math.round(canvas.clientHeight*ratio));
  if (!pixels || W!==canvas.width || H!==canvas.height) {
    canvas.width=layer.width=W; canvas.height=layer.height=H;
    raster=ink.createImageData(W,H);pixels=new Uint32Array(raster.data.buffer);
    pick=new Int32Array(W*H);depth=new Float32Array(W*H);
  }
  ctx.clearRect(0,0,W,H);
  pixels.fill(0);pick.fill(-1);depth.fill(Infinity);
  const scale=Math.min(W*.89/fit[0],H*.80/fit[1])*zoom;
  const ox=W/2+dx*ratio, oy=H*.48+dy*ratio;
  const co=Math.cos(angle), si=Math.sin(angle), ce=Math.cos(elevation), se=Math.sin(elevation);
  const u=[co,si,0], v=[si*se,-co*se,-ce], z=[-si*ce,co*ce,-se];
  const project=(x,y,q)=>[ox+scale*(x*u[0]+y*u[1]),oy+scale*(x*v[0]+y*v[1]+q*v[2])];
  ctx.lineWidth=ratio*.8;
  const plane=limits[0][2]-center[2]-.02*span;
  const line=(a,b,color)=>{
    ctx.strokeStyle=color;ctx.beginPath();ctx.moveTo(...a);ctx.lineTo(...b);ctx.stroke();
  };
  let step=grid;
  while(step*scale<15*ratio) step*=2;
  const half=Math.ceil(span*1.05/step)*step;
  for (let t=-half;t<=half+.01*step;t+=step) {
    const c=Math.abs(t)<step/2?"#2a4357":"#1a2d3e";
    line(project(t,-half,plane),project(t,half,plane),c);
    line(project(-half,t,plane),project(half,t,plane),c);
  }
  const r=Math.max(1,Math.round(ratio*Math.min(3,(visible.length<4000?1.65:1.1)*Math.sqrt(zoom))));
  const offsets=[];
  for(let y=-r;y<=r;y++)for(let x=-r;x<=r;x++)
    if(x*x+y*y<=r*r+.5) offsets.push(y*W+x);
  selectedXY=null;
  for (let n=0;n<visible.length;n++) {
    const x=xyz[3*n]-center[0], y=xyz[3*n+1]-center[1], q=xyz[3*n+2]-center[2];
    const X=Math.round(ox+scale*(x*u[0]+y*u[1]));
    const Y=Math.round(oy+scale*(x*v[0]+y*v[1]+q*v[2]));
    if (X<r||X>=W-r||Y<r||Y>=H-r) continue;
    if (n===choice) selectedXY=[X,Y];
    const D=x*z[0]+y*z[1]+q*z[2], base=Y*W+X;
    for (let p=0;p<offsets.length;p++) {
      const j=base+offsets[p];
      if (D<=depth[j]) {
        depth[j]=D;pick[j]=n;pixels[j]=colors[n];
      }
    }
  }
  ink.putImageData(raster,0,0);ctx.drawImage(layer,0,0);
  if (selectedXY) {
    ctx.beginPath();ctx.arc(...selectedXY,8*ratio,0,2*Math.PI);
    ctx.lineWidth=4*ratio;ctx.strokeStyle="#040914ad";ctx.stroke();
    ctx.lineWidth=1.7*ratio;ctx.strokeStyle="#ffffff";ctx.stroke();
  }
  ctx.font="600 "+(12*ratio)+"px monospace";ctx.textAlign="center";
  const a=[ratio*57,H-50*ratio], len=ratio*30;
  ctx.lineWidth=ratio*1.75;
  for (let k=0;k<3;k++) {
    const c=["#ff9488","#76e4be","#7ebdff"][k];
    if (Math.hypot(u[k],v[k])<.08) continue;
    line(a,[a[0]+u[k]*len,a[1]+v[k]*len],c);
    ctx.fillStyle=c;ctx.fillText("XYZ"[k],a[0]+u[k]*len*1.36,a[1]+v[k]*len*1.36+4*ratio);
  }
  set("viewInfo",zoom.toFixed(1)+"×　网格 "+Number(step.toPrecision(3))+" mm");
}
function selectAt(x,y) {
  if (!pick) return;
  x=Math.round(x*ratio);y=Math.round(y*ratio);
  let min=(14*ratio)**2, hit=-1;
  const r=Math.ceil(14*ratio);
  for(let b=Math.max(0,y-r);b<=Math.min(canvas.height-1,y+r);b++)
    for(let a=Math.max(0,x-r);a<=Math.min(canvas.width-1,x+r);a++) {
      const n=pick[b*canvas.width+a], dist=(x-a)**2+(y-b)**2;
      if (n>=0 && dist<min) {min=dist;hit=n;}
    }
  if (hit>=0) inspect(hit);
}
function scaleBy(f,x=canvas.clientWidth/2,y=canvas.clientHeight*.48) {
  const newZoom=Math.min(80,Math.max(.12,zoom*f));
  const t=newZoom/zoom;
  dx=dx*t+(x-canvas.clientWidth/2)*(1-t);
  dy=dy*t+(y-canvas.clientHeight*.48)*(1-t);
  zoom=newZoom;redraw();
}
$("plus").onclick=()=>scaleBy(1.35);
$("minus").onclick=()=>scaleBy(1/1.35);
canvas.onwheel=e=>{
  e.preventDefault();scaleBy(Math.exp(-e.deltaY*.0016),e.offsetX,e.offsetY);
};
canvas.oncontextmenu=e=>e.preventDefault();
const fingers=new Map();
let moved=false, origin;
const position=e=>{
  const box=canvas.getBoundingClientRect();
  return [e.clientX-box.left,e.clientY-box.top];
};
canvas.onpointerdown=e=>{
  canvas.setPointerCapture(e.pointerId);
  fingers.set(e.pointerId,position(e));
  moved=fingers.size>1;
  origin=position(e);
};
function pinch() {
  const [[x,y],[xx,yy]]=[...fingers.values()];
  return [(x+xx)/2,(y+yy)/2,Math.max(1,Math.hypot(x-xx,y-yy))];
}
canvas.onpointermove=e=>{
  if (!fingers.has(e.pointerId)) return;
  const [x,y]=position(e), [xx,yy]=fingers.get(e.pointerId);
  if (Math.hypot(origin[0]-x,origin[1]-y)>3) moved=true;
  if (fingers.size>1) {
    const old=pinch();fingers.set(e.pointerId,[x,y]);
    const cur=pinch();scaleBy(cur[2]/old[2],old[0],old[1]);
    dx+=cur[0]-old[0];dy+=cur[1]-old[1];
  } else {
    if (!moved) return;
    fingers.set(e.pointerId,[x,y]);
    if (e.shiftKey || e.buttons!==1) {dx+=x-xx;dy+=y-yy;}
    else {
      angle+=(x-xx)*.008;
      elevation=Math.min(Math.PI/2,Math.max(-Math.PI/2,elevation+(y-yy)*.008));
    }
  }
  redraw();
};
canvas.onpointerup=e=>{
  if (!moved && fingers.has(e.pointerId)) selectAt(...position(e));
  fingers.delete(e.pointerId);
};
canvas.onpointercancel=canvas.onlostpointercapture=e=>fingers.delete(e.pointerId);


function inspect(n) {
  if (!visible.length) return;
  choice=Math.min(visible.length-1,Math.max(0,n));
  const idx=visible[choice], i=data.offsets[idx], op=data.parts[data.section[idx]];
  $("prev").disabled=choice===0;$("next").disabled=choice===visible.length-1;
  const seconds=((data.u32(i+120)-data.start)>>>0)/1000;
  set("ordinal",fmt(choice+1)+" / "+fmt(visible.length));
  const line=data.u32(i+124), tool=op.tool?"T"+op.tool:"刀号未知";
  set("opName",tool+" · "+op.name+(line?"  /  行 "+line:"")+"  /  +"+seconds.toFixed(2)+" s");
  clear($("coords"));clear($("values"));
  function item(id,text) {
    const span=document.createElement("span");span.textContent=text;$(id).append(span);
  }
  if (data.machine) item("coords","MCS");
  for(let k=0;k<3;k++)item("coords","XYZ"[k]+" "+data.xyz(i,k).toFixed(3));
  if (data.machine) {
    item("coords","A "+(data.i32(i+144)/1000).toFixed(3)+"°");
    item("coords","C "+(data.i32(i+152)/1000).toFixed(3)+"°");
  }
  for(let m=0;m<4;m++) {
    const v=data.metric(i,m), name=["S","F","RMS","主峰"][m];
    item("values",name+" "+(Number.isFinite(v)?v+" "+units[m]:"—"));
  }
  item("values",data.u32(i+128)+" rpm");
  spectrum();redraw();
}
$("prev").onclick=()=>inspect(choice-1);
$("next").onclick=()=>inspect(choice+1);
function spectrum() {
  const el=$("spectrum");
  if (!data || choice<0 || !el.clientWidth) return;
  const i=data.offsets[visible[choice]];
  const w=el.clientWidth,h=el.clientHeight, r=Math.min(devicePixelRatio||1,2);
  el.width=w*r;el.height=h*r;
  const c=el.getContext("2d");c.scale(r,r);
  c.font="11px monospace";
  if (data.i16(i+20)===-32768) {
    set("fft","无匹配音频");
    c.fillStyle="#92a7bc";c.fillText("当前采样点没有同步频谱",8,h/2);return;
  }
  const hz=data.u16(i+22), width=w-44, height=h-30, x=30, y=h-20;
  set("fft","96 带 · "+(hz?hz+" Hz":"无主峰"));
  c.fillStyle="#92a7bc";
  for (const a of [0,32,64,96]) {
    const pos=y-(96-a)*height/96;
    c.fillText(String(-a),0,pos+4);c.fillRect(x,pos,width,0.3);
  }
  for(let k=0;k<=8;k+=2)c.fillText(k+"k",x+k*width/8-6,h-3);
  const ramp=c.createLinearGradient(0,y,0,y-height);
  ramp.addColorStop(0,"#305aaf");ramp.addColorStop(.5,"#35dfcb");ramp.addColorStop(1,"#ffd37e");
  c.fillStyle=ramp;
  for(let k=0;k<96;k++) {
    const b=data.a[i+24+k];
    c.fillRect(x+k*width/96,y,Math.max(1,width/96-.8),-b*height/96);
  }
  if (hz) {c.fillStyle="#fff";c.fillRect(x+width*hz/8000,y,1,-height);}
}
new ResizeObserver(()=>{redraw();spectrum();}).observe($("stage"));
if (startCode) {login(startCode[1]);startCode=null;} else $("pin").focus();

