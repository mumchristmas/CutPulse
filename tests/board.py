"""Read WM100 status or replay real frames on a USB-connected unconfigured board."""
from mic import rpc,root
import io,sys,struct,pathlib,json
data=pathlib.Path(sys.argv[2])
sys.path.insert(0,str(data/'WM-100 IoT 采集评估'))
import edge
def status():
    s=rpc(4,b'\0').decode()
    print(s,flush=True)
    return dict((k,int(v)) for k,v in (x.split('=') for x in s.split()))
def read(i,n):
    out=bytearray()
    while len(out)<n:
        r=rpc(4,struct.pack('<BI',i,len(out)))
        if not r:raise IOError
        out.extend(r)
    return bytes(out[:n])
s=status()
if '--replay' in sys.argv:
    assert s['state']==0 and s['samples']==0
    stream=next((data/'WM-100采集记录').glob('*翻面*/*.jsonl')).open()
    sample=next(j['response'] for j in map(json.loads,stream) if j['event']=='sample')
    ref=io.BytesIO()
    w=edge.Writer(ref)
    for ms,feed,rpm,run,expected in [(100,0,0,0,100),(3200,0,0,0,500),(3300,600,12000,1,100),(6400,600,12000,1,200)]:
        d=sample['data']
        d.update(feed=feed,spindleSpeed=rpm,status=run)
        w.push(ms/1000,d)
        body=edge.encode(sample)
        for off in range(0,len(body),850):
            flags=2*(off==0)+(off+850>=len(body))
            r=rpc(4,struct.pack('<BIB',1,ms,flags)+body[off:off+850])
        s=status()
        assert s['ms']==expected
    ref.seek(0)
    r=read(2,s['bytes'])
    assert list(edge.records(io.BytesIO(r)))==list(edge.records(ref))
    assert read(3,20)==struct.pack('<4s4I',b'WMT1',100,3200,3300,6400)
    print('USB WME2 WMT1 decoded OK')
if '--export' in sys.argv:
    import datetime
    out=root/'evidence'/datetime.datetime.now().strftime('%Y%m%d-%H%M%S')
    out.mkdir()
    for i,ext,n in [(2,'wme',s['bytes']),(3,'wmt',4+s['samples']*4),(4,'pcm',s['pcm']),(6,'wmb',s.get('wmb',0))]:
        if n:(out/('events.'+ext)).write_bytes(read(i,n))
    assert status()['events']==s['events'],'Audio changed during copy'
