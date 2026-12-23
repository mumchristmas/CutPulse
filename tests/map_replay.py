"""Run the capture parser and spatial join against one complete T1 operation."""
from pathlib import Path
import base64
import ctypes as ct
import json
import struct
import subprocess
import sys
import tempfile
root = Path(__file__).resolve().parents[1]
source = next(Path(sys.argv[1]).glob('*.jsonl'))
example = (Path(sys.argv[2]) if len(sys.argv)>2 else root/'evidence/local/flip_t1.bin').read_bytes()
n, = struct.unpack_from('<I',example)
with tempfile.TemporaryDirectory() as d:
    test=Path(d)/'test.c'
    test.write_text('''#include "edge.h"
#include "toolmap.h"
#include <string.h>
static edge_t state;
int put(const char *src, unsigned t, unsigned rtt) {
    if(edge_push(&state,src,t,0)<0)return -1;
    snapshot_t *s=&state.now;
    if(s->map_point && s->tool==1 && s->pos[8]<12000) {
        wm_map_add(t-rtt/2, s->map_frame,s->tool,s->pos+6,s->feed,s->load[0],rtt<=150);
        return 1;
    }
    return 0;
}
void audio(unsigned t, int rms, const char *bins) {
    wm_spectrum_t f={.center_ms=t,.rms10=rms,.hz=47};
    memcpy(f.bands,bins,WM_BANDS);
    wm_map_fft(&f);
}
unsigned count(void) {
    wm_span_t s=wm_map_span(0);
    return s.end-s.first;
}
''')
    lib=Path(d)/'replay.so'
    subprocess.run(['cc','-shared','-O2','-fPIC','-Icomponents/app_capture',
        '-Icomponents/cjson','-Icomponents/app_metrics/include',str(test),
        'components/app_capture/edge.c','components/cjson/cJSON.c',
        'components/app_metrics/toolmap.c','-lm','-o',str(lib)],check=True,cwd=root)
    api=ct.CDLL(str(lib))
    api.put.argtypes=[ct.c_char_p,ct.c_uint,ct.c_uint]
    api.audio.argtypes=[ct.c_uint,ct.c_int,ct.c_char_p]
    assert api.wm_map_init()
    events=[]
    for raw in source.open():
        j=json.loads(raw)
        t=j.get('elapsed_s',0)
        if 2395<=t<=3694:
            if j['event']=='audio_spectrum':
                events.append((t+.136,api.audio,(round(t*1000),round(j['rms_dbfs']*10),base64.b64decode(j['bands']))))
            if j['event']=='sample' and 2396<=t<=3693:
                events.append((t,api.put,(json.dumps(j['response'],ensure_ascii=False).encode(),round(t*1000),round(j['latency_ms']))))
    for t,f,args in sorted(events,key=lambda v:v[0]):
        value=f(*args)
        if f is api.put:
            assert value>=0
    assert api.count()==n,(api.count(),n)
    dots=ct.create_string_buffer(n*20)
    assert api.wm_map_copy(1,n,dots)
    bands=ct.create_string_buffer(96)
    matched=0
    same_fft=0
    for i in range(n):
        p=struct.unpack_from('<3iHhhH',dots,i*20)
        ref=struct.unpack_from('<3iHhhH',example,4+i*20)
        assert p[:5]==ref[:5],(i,p,ref)
        if api.wm_map_bands(i+1,bands):
            matched+=1
            j=4+n*20+i*96
            same_fft+=bands.raw==example[j:j+96]
    assert matched/n>.98 and same_fft/matched>.98
    print('points',n,'same XYZ/F/S',n,'matched',matched,'same 96-band spectrum',same_fft,'(ms clock rounding at ties)')
    api.wm_map_free()
