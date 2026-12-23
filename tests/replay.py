import io,json,ctypes as c,sys,tempfile,subprocess,pathlib
root=pathlib.Path(__file__).resolve().parents[1]
data=pathlib.Path(sys.argv[1])
sys.path.insert(0,str(data/'WM-100 IoT 采集评估'))
import edge
with tempfile.TemporaryDirectory() as tmp:
    f=pathlib.Path(tmp)/'run.c'
    f.write_text('#include "edge.h"\n#include "wm_settings.h"\nstatic edge_t e; int push(const char*s,long long t,int gap){return edge_push(&e,s,t,gap);} int period(void){wm_settings_t s=wm_defaults();return wm_period_ms(wm_target_hz(&s,e.moving,e.boost));} void *frame(void){return e.frame;}')
    subprocess.run(['cc','-O2','-shared','-fPIC','-Icomponents/app_capture','-Icomponents/cjson','-Icomponents/app_metrics/include',str(f),'components/app_capture/edge.c','components/cjson/cJSON.c','-lm','-o',tmp+'/test.so'],cwd=root,check=True)
    lib=c.CDLL(tmp+'/test.so')
    lib.frame.restype=c.c_void_p
    lib.push.argtypes=[c.c_char_p,c.c_longlong,c.c_int]
    assert lib.push(b'{}',0,0)==-1
    actual=io.BytesIO(b'WME2');actual.seek(4)
    ref=io.BytesIO();w=edge.Writer(ref);poll=edge.Poll(dense=True)
    count=0;errors=0
    for line in next((data/'WM-100采集记录').glob('*翻面*/*.jsonl')).open():
        j=json.loads(line)
        if j['event']!='sample':continue
        ms=round(j['elapsed_s']*1000)
        s=j['response']['data']
        n=lib.push(edge.encode(j['response']),ms,0)
        assert n>=0,(count,s.keys())
        actual.write(c.string_at(lib.frame(),n))
        w.push(ms/1000,s)
        errors+=lib.period()!=round(poll.next(ms/1000,s)*1000)
        count+=1
    ref.seek(0);actual.seek(0)
    diff=0
    import itertools
    for a,b in itertools.zip_longest(edge.records(ref),edge.records(actual)):
        if a!=b:
            if not diff and a and b:print([(x,y) for x,y in zip(a["state"],b["state"]) if x!=y][:1])
            if not diff:print('first mismatch',a and a['ms'],b and b['ms'],[k for k in a if a[k]!=b[k]] if a and b else '')
            diff+=1
    print('frames',count,'records',w.count,'period mismatches',errors,'record mismatches',diff)
    assert not(diff or errors)
