"""Rebuild the T1 example from the local fixture session (requires numpy).
Embeds only sampled WCS + metrics, never NC text, raw PCM or network settings.
Run from project root with the session folder as the only argument.
"""
import base64
import ctypes
import json
import pathlib
import struct
import subprocess
import sys
import tempfile
import wave

import numpy as np

folder = pathlib.Path(sys.argv[1])
source = next(folder.glob('*.jsonl'))
frames, rows = [], []
events = []
with tempfile.TemporaryDirectory() as tmp:
    wrapper = pathlib.Path(tmp) / 'parse.c'
    wrapper.write_text('''#include "edge.h"
static edge_t edge;
int eligible(const char *s) {
  return edge_push(&edge,s,0,0)>=0 && edge.now.map_point;
}
''')
    lib = str(wrapper.with_suffix('.so'))
    subprocess.run(['cc','-O2','-shared','-fPIC','-Icomponents/app_capture',
                    '-Icomponents/cjson','-Icomponents/app_metrics/include', str(wrapper), 'components/app_capture/edge.c',
                    'components/cjson/cJSON.c','-lm','-o',lib],check=True)
    eligible=ctypes.CDLL(lib).eligible
    eligible.argtypes=[ctypes.c_char_p]
    for raw in source.open():
        j=json.loads(raw)
        kind=j['event']
        if kind in ('audio_start','audio_gap'):
            events.append((j['elapsed_s'],j.get('wav_frame',0)))
        if kind=='audio_spectrum' and 2390<=j['elapsed_s']<=3700:
            frames.append((j['elapsed_s'],j['rms_dbfs'],base64.b64decode(j['bands'])))
        if kind!='sample' or not 2396<=j['elapsed_s']<=3693:
            continue
        d=j['response']['data']
        if (d['toolInfo']['toolNo']==1 and d['WCS'][2]<12
            and eligible(json.dumps(j['response'],ensure_ascii=False).encode())):
            assert d['originOffset']['index']=='G54' and d['MCS'][3:]==[0,0,0]
            rows.append((j['elapsed_s']-j['latency_ms']/2000,d['WCS'][:3],
                         d['feed'],d['load'][0],j['latency_ms']))
# Recover the exact dominant bin from the 2048 PCM samples that produced
# each recorded spectrum. Check alignment against the recorded band maxima.
with wave.open(str(next(folder.glob('*.wav'))),'rb') as w:
    assert (w.getframerate(),w.getnchannels(),w.getsampwidth())==(16000,1,2)
    t0,start=max(e for e in events if e[0]<2390)
    assert not any(2390<=t<=3700 for t,_ in events)
    off=round((frames[0][0]-t0-.064)*16000)+start
    w.setpos(off)
    pcm=np.frombuffer(w.readframes((len(frames)-1)*1600+2048),'<i2')
hz=[]
win=np.hanning(2048)
for i in range(0,len(frames),128):
    chunk=frames[i:i+128]
    samples=pcm[(i+np.arange(len(chunk)))[:,None]*1600+np.arange(2048)]
    spec=abs(np.fft.rfft(samples*win))[:,1:]
    db=np.rint(np.clip(96+20*np.log10(spec.max(axis=1)*2/(win.sum()*32768)),0,96))
    assert np.array_equal(db,[max(f[2]) for f in chunk])
    hz.extend(np.floor((spec.argmax(axis=1)+1)*16000/2048+.5).astype(int))
ts=np.array([f[0] for f in frames])
dst=pathlib.Path(sys.argv[2]) if len(sys.argv)>2 else pathlib.Path('evidence/local/flip_t1.bin')
dst.parent.mkdir(parents=True,exist_ok=True)
bands=bytearray()
errors=[]
with dst.open('wb') as out:
    out.write(struct.pack('<I',len(rows)))
    for t,xyz,feed,s,rtt in rows:
        i=int(ts.searchsorted(t))
        i=min([i-1,i],key=lambda k:abs(ts[k]-t))
        delta=abs(ts[i]-t)*1000
        valid=delta<=75 and rtt<=150
        if valid:
            errors.append(delta)
        out.write(struct.pack('<3iHhhH',*[round(x*1000) for x in xyz],
                              feed,round(10*s),round(10*frames[i][1]) if valid else -32768,
                              hz[i] if valid else 0))
        bands.extend(frames[i][2] if valid else bytes(96))
    out.write(bands)
print('points',len(rows),'matched',len(errors),'ms p50/p95/max',np.percentile(errors,[50,95,100]))
print('max S',max(rows,key=lambda r:r[3]),'bytes',dst.stat().st_size)
