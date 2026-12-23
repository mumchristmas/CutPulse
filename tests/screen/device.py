"""Bounded checks via mosaico.py only. Run a step after inspecting the preceding screen."""
import os,base64,json,struct,subprocess,sys,time
from pathlib import Path
root=Path(__file__).resolve().parents[2]
out=Path(os.environ.get('WM_CAPTURE_DIR', root/'evidence/ui/device'))
out.mkdir(parents=True,exist_ok=True)
device,cmd=sys.argv[1:3]
endpoint=os.environ.get('WM_TEST_ENDPOINT','')
route=['--endpoint',endpoint] if endpoint else []
def iris(*args):
    p=subprocess.run([sys.executable,'mosaico.py','iris',*args,'--device-id',device,*route,'--project','projects/wm100','--json'],cwd=root.parents[1],text=True,capture_output=True,timeout=40)
    if p.returncode:
        raise RuntimeError(f"{args[0]} failed, exit {p.returncode}: {p.stderr[-200:]}")
    result=json.loads(p.stdout)
    if not result.get('ok'):raise RuntimeError(result.get('message','Iris request failed'))
    if result.get('device_id')!=device:raise RuntimeError('unexpected device')
    return result
def rpc(service,method,payload):
    return base64.b64decode(iris('rpc',str(service),str(method),'--payload-hex',payload.hex())['response']['payload_base64'])
def tap(x,y):
    for phase in (0,2):
        buf=struct.pack('<BBhhHI',phase,0,x,y,0,int(time.monotonic()*1000)&0xffffffff)
        if rpc(4097,1,buf)!=buf:raise RuntimeError('unexpected pointer response')
    time.sleep(.25)
def screenshot(name):
    f=out/(name+'.png')
    # A busy data link can reject a screen read. Never repeat the preceding tap.
    for attempt in range(3):
        try:
            result=iris('screenshot',str(f))
            break
        except RuntimeError as e:
            if attempt==2 or 'screenshot failed, exit 4' not in str(e): raise
            time.sleep(1)
    (out/(name+'.json')).write_text(json.dumps(result,indent=2))
    print(name,f.stat().st_size)
d=iris('device-status')['device']
print('active',d['project_name'],d['app_version'],d['boot_id'],d['crash_count'],flush=True)
if endpoint and (d["endpoint"]!=endpoint or
                 (endpoint.startswith("tcp:") and d["transport"]!=2)):
    raise RuntimeError("unexpected transport")
if d['project_name']!='wm100' or d['app_version']!=(root/'version.txt').read_text().strip():raise RuntimeError('wrong app')
if cmd=='tap':
    tap(int(sys.argv[3]),int(sys.argv[4]))
    screenshot(sys.argv[5])
elif cmd=='drag':
    x,y,X,Y=map(int,sys.argv[3:7])
    for phase,u,v in [(0,x,y),(1,(x+X)//2,(y+Y)//2),(1,X,Y),(2,X,Y)]:
        buf=struct.pack('<BBhhHI',phase,0,u,v,0,int(time.monotonic()*1000)&0xffffffff)
        if rpc(4097,1,buf)!=buf:raise RuntimeError('unexpected pointer response')
    time.sleep(.4)
    screenshot(sys.argv[7])
elif cmd=='show':screenshot(sys.argv[3])
elif cmd=='status':
    print(rpc(100,4,b'\0').decode())
    print(rpc(100,2,b'').decode())
elif cmd in ('rolling', 'frozen'):
    # Read-only checks. A paused codec may finish one in-flight block.
    def snapshot():
        job=dict(word.split("=", 1) for word in rpc(100,4,b'\x07').decode().split())
        assert job['rec'] in ('0','3') and job['writing']=='0',job
        return dict((k,int(v)) for k,v in
                    (word.split('=') for word in rpc(100,4,b'\0').decode().split()))
    first=snapshot()
    time.sleep(9 if cmd=='rolling' else 1)
    last=snapshot()
    for key in ('session','events','pcm','wmb'):
        assert first[key]==last[key],(key,first[key],last[key])
    delta=last['frames']-first['frames']
    if cmd=='rolling':
        assert delta>80,delta
    else:
        assert delta==0,delta
    print(cmd,first['session'],first['frames'],last['frames'],'delta',delta)
elif cmd=='levels':
    raw=rpc(100,3,b'')
    if len(raw)==960:
        rows=list(struct.iter_unpack('<6h',raw))
        print(min(row[0] for row in rows)/10,max(row[0] for row in rows)/10,sum(row[5] for row in rows))
        (out/'levels.json').write_text(json.dumps(rows))
    else: print(raw.decode())
elif cmd=='tones':
    # Open Sound and pause first so the diagnostic is not replaced by live FFT.
    import wave,math,tempfile
    state=rpc(100,4,b'\0').decode()
    assert 'active=0' in state and 'state=2 ' in state,state
    with tempfile.TemporaryDirectory() as folder:
        path=Path(folder)/'reference.wav'
        with wave.open(str(path),'wb') as w:
            w.setparams((1,2,16000,0,'NONE',''))
            for hz,volume in [(1000,2000),(3500,1500),(6000,1200)]:
                w.writeframes(b'\0\0'*4800)
                n=20480
                w.writeframes(b''.join(struct.pack('<h',round(volume*math.sin(2*math.pi*hz*i/16000)*min(1,i/512,(n-1-i)/512))) for i in range(n)))
        if rpc(100,4,b'\x0a') != b'\x0a':
            raise RuntimeError('Meter diagnostic not acknowledged')
        t=time.monotonic()
        play=subprocess.Popen(['afplay',str(path)])
        time.sleep(2.7)
        screenshot('during')
        assert play.wait(timeout=10)==0
        time.sleep(max(0,8.6-(time.monotonic()-t)))
    screenshot('waterfall')
    print(rpc(100,2,b'').decode())
elif cmd=='spectrum':
    import statistics
    def status():
        return dict((k,int(v)) for k,v in (x.split('=') for x in rpc(100,4,b'\0').decode().split()))
    meta=status()
    print(meta,flush=True)
    first=max(1,meta['frames']-79)
    frames=[]
    for n in range(first,meta['frames']+1,8):
        raw=rpc(100,4,struct.pack('<BII',5,meta['session'],n))
        for idx,t,cost,hz,rms,b in struct.iter_unpack('<IIIHh96s',raw):
            assert idx==first+len(frames)
            frames.append(dict(index=idx,center_ms=t,fft_us=cost,peak_hz=hz,dbfs=rms/10,bands=list(b)))
    end=status()
    assert end['session']==meta['session'] and end['frames']==meta['frames']
    timing=rpc(100,2,b'').decode()
    sample=rpc(100,3,b'')
    assert len(sample)==960,timing
    levels=list(struct.iter_unpack('<6h',sample))
    gaps=[b['center_ms']-a['center_ms'] for a,b in zip(frames,frames[1:])]
    costs=[a['fft_us'] for a in frames]
    summary=dict(status=meta,timing=timing,min_gap_ms=min(gaps),max_gap_ms=max(gaps),
        median_fft_us=statistics.median(costs),max_fft_us=max(costs),mean_fft_us=round(statistics.mean(costs),1),
        clipped=sum(row[5] for row in levels),tones={})
    for hz in [1000,3500,6000]:
        matches=[a for a in frames if abs(a['peak_hz']-hz)<=8]
        summary['tones'][hz]=dict(matches=len(matches),max_dbfs=max((a['dbfs'] for a in matches),default=None),
            frequencies=sorted(set(a['peak_hz'] for a in matches)))
    (out/'tones.json').write_text(json.dumps(dict(summary=summary,frames=frames,levels=levels),indent=1))
    print(summary)
