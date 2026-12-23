"""Exercise the production parser, pairing queue, writer and seek index on a full session.
Usage: python tests/history_replay.py SESSION_FOLDER OUTPUT_FOLDER
The original WAV supplies peak bins. Archived microphone bands and RMS use the
synchronized session log. Never write into the original recording directory.
"""
import base64
import ctypes as ct
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave
import numpy as np

root=Path(__file__).resolve().parents[1]
src,folder=(Path(x).resolve() for x in sys.argv[1:3])
assert src!=folder and src not in folder.parents and not folder.exists()
folder.mkdir()
with tempfile.TemporaryDirectory() as tmp:
    test=Path(tmp)/'load.c'
    test.write_text('''#include "edge.h"
#include "history.h"
#include <string.h>
static edge_t e;
int step(const char *json, unsigned ms,unsigned rtt,int gap){
    int len=edge_push(&e,json,ms,gap);
    if(len<0)return -1;
    const snapshot_t *s=&e.now;
    wm_observation_t v={.ms=ms-rtt/2,.rtt=rtt,.frame=s->map_frame,.op_line=s->op_line,
       .tool=s->tool,.line=s->line,.rpm=s->rpm,.feed=s->feed,.temp=s->temp,
       .state=s->status,.finished=s->finished,.plot=s->map_point,.machine=s->machine,.gap=gap};
    memcpy(v.program,s->program,sizeof v.program);
    memcpy(v.operation,s->operation,sizeof v.operation);
    memcpy(v.pos,s->pos,sizeof v.pos);
    memcpy(v.load,s->load,sizeof v.load);
    if(!wm_history_enqueue(&v))return -1;
    wm_history_pump(ms);
    return len;
}
void sound(unsigned ms, int rms, unsigned hz, const char *bands){
    wm_spectrum_t f={.center_ms=ms,.rms10=rms,.hz=hz};
    memcpy(f.bands,bands,96);
    wm_history_audio(&f);
}
''')
    lib=Path(tmp)/'h.so'
    subprocess.run(['cc','-O2','-shared','-fPIC','-Icomponents/app_capture',
        '-Icomponents/cjson','-Icomponents/app_metrics/include',str(test),
        'components/app_capture/edge.c','components/cjson/cJSON.c',
        'components/app_metrics/history.c','-lm','-o',str(lib)],check=True,cwd=root)
    h=ct.CDLL(str(lib))
    h.wm_history_mount.argtypes=[ct.c_char_p,ct.c_uint64]
    assert h.wm_history_mount(bytes(folder),128<<20)
    h.step.argtypes=[ct.c_char_p,ct.c_uint,ct.c_uint,ct.c_int]
    h.sound.argtypes=[ct.c_uint,ct.c_int,ct.c_uint,ct.c_char_p]
    h.wm_history_status.argtypes=[ct.c_char_p,ct.c_size_t]
    buf=ct.create_string_buffer(400)
    fft=[]
    first=2235
    assert h.wm_record_begin(first*1000)
    with wave.open(str(next(src.glob('*.wav'))),'rb') as w:
        assert w.getframerate()==16000 and w.getnchannels()==1 and w.getsampwidth()==2
        samples=np.frombuffer(w.readframes(w.getnframes()),'<i2')
    name=next(src.glob('*.jsonl'))
    for raw in name.open():
        j=json.loads(raw)
        if j['event'] in ('audio_start','audio_gap'):
            epoch=j['elapsed_s'];offset=j.get('wav_frame',0)
        t=j.get('elapsed_s',0)
        if t>=first-1 and j['event']=='audio_spectrum':
            i=offset+round((t-epoch-.064)*16000)
            fft.append((round(t*1000),round(j['rms_dbfs']*10),base64.b64decode(j['bands']),i))
    win=np.hanning(2048)
    events=[]
    for i in range(0,len(fft),128):
        batch=fft[i:i+128]
        frames=samples[np.array([r[3] for r in batch])[:,None]+np.arange(2048)]
        freq=np.abs(np.fft.rfft(frames*win))[:,1:]
        levels=np.rint(np.clip(96+20*np.log10(freq.max(1)*2/(win.sum()*32768)),0,96))
        assert np.array_equal(levels,[max(r[2]) for r in batch])
        for (t,r,b,_),k in zip(batch,freq.argmax(axis=1)):
            events.append((t+136,t,r,round((int(k)+1)*16000/2048),b))
    count=total=last=idx=0
    for raw in name.open():
        if not raw.startswith('{"event":"sample"'):continue
        j=json.loads(raw)
        if j['elapsed_s']<first:continue
        ms=round(j['elapsed_s']*1000)
        while idx<len(events) and events[idx][0]<=ms:
            _,t,r,hz,b=events[idx];idx+=1
            h.sound(t,r,hz,b)
        size=h.step(json.dumps(j['response'],ensure_ascii=False).encode(),ms,round(j['latency_ms']),j['segment']!=last)
        assert size>=0
        total+=size
        last=j['segment'];count+=1
    assert h.wm_record_end(ms)
    h.wm_history_pump(ms+500)
    h.wm_history_status(buf,len(buf))
    print(buf.value.decode(),'input frames',count,'USB delta bytes',total)
    h.wm_history_stop()
jobs=sorted(folder.glob('*.wmj'))
for f in jobs:
    data=f.read_bytes()
    n=len(data)//192
    assert not len(data)%192
    end=struct.unpack_from('<7I',data,len(data)-192)
    print(f.name,len(data),'sections, frames, points, dropped, end ms, partial',end[1:])
    for row in range(n-1-end[1],n-1):
        tag,first,stop,count,frame,tool,line,current,caption=struct.unpack_from('<8I64s',data,row*192)
        print('T%d'%tool,caption.split(b'\0')[0].decode(),line,current,count,first,stop)
    assert end[4]==0 and end[6]==0
assert len(jobs)==1 and end[1]==4 and end[2]>48000 and end[3]>40000
