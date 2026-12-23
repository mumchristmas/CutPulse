"""Numerically check device FFT, frame alignment and WMB1 peaks against the desktop code."""
from pathlib import Path
from array import array
import subprocess, tempfile, struct, sys, random, runpy, math, io, wave
root=Path(__file__).resolve().parents[1]
workspace=Path(sys.argv[1]).resolve()
desktop=runpy.run_path(str(workspace/'WM-100 API 采集.py'))
rate=16000
def signal(f,n=6):
    return array('h',(int(10000*math.sin(math.tau*f*i/rate)) for i in range(n*1600)))
rng=random.Random(41)
pcm=signal(0)+signal(1000)+signal(3482)+signal(6000)+signal(2608)+array('h',[32767,-32768]*2400)
pcm.extend(rng.randrange(-12000,12000) for _ in range(16000))
path=next((workspace/'WM-100采集记录').glob('*翻面*/*.wav'),None)
if path:
    with wave.open(str(path)) as w:
        if (w.getnchannels(),w.getframerate(),w.getsampwidth())==(1,16000,2) and w.getnframes()>=2710*rate:
            w.setpos(2700*rate);pcm.frombytes(w.readframes(10*rate));print('added 10 s of machining audio')
stereo=array('h',[0]*(2*len(pcm)))
stereo[::2]=pcm
with tempfile.TemporaryDirectory() as tmp:
    f=Path(tmp)/'run.c'
    f.write_text('''#include "spectrum.h"
#include <stdio.h>
static wm_fft_t fft;
static int16_t input[WM_HOP*2];
int main(void){
    wm_fft_init(&fft);
    wm_spectrum_t frame={0};wm_second_t sum={0},out;
    fwrite("WMB1",1,4,stderr);
    while(fread(input,sizeof(input),1,stdin)){
        if(wm_fft_push(&fft,input,&frame)){
            frame.center_ms=64+100*frame.index++;
            if(wm_second_add(&sum,&frame,&out))fwrite(&out,sizeof out,1,stderr);
            fwrite(&frame,sizeof frame,1,stdout);
        }
    }
    if(sum.count)fwrite(&sum,sizeof sum,1,stderr);
}
''')
    subprocess.run(['cc','-std=c11','-Wall','-Wextra','-Werror','-O2','-Icomponents/app_capture','-Icomponents/app_metrics/include',str(f),'components/app_capture/spectrum.c','-lm','-o',tmp+'/run'],cwd=root,check=True)
    proc=subprocess.run([tmp+'/run'],input=stereo.tobytes(),capture_output=True,check=True)
frames=list(struct.iter_unpack('<IIIHh96s',proc.stdout))
ref=list(desktop['Spectrum'](rate).block(pcm.tobytes(),0))
assert len(frames)==len(ref)
out=io.BytesIO(); writer=desktop['Bands'](out)
diff=[]
for (stamp,bands,rms),(_,ms,_,hz,db,values) in zip(ref,frames):
    assert round(stamp*1000)==ms
    writer.push(stamp,rms,bands)
    assert round(rms*10)==db
    diff.extend(abs(a-b) for a,b in zip(bands,values))
writer.flush()
print(len(frames),'frames',len(diff),'bands, differences',sum(bool(v) for v in diff),'max',max(diff))
print('tones', [frames[i][3] for i in (7,14,20,26)])
print('WMB1 exact',out.getvalue()==proc.stderr)
assert sum(bool(v) for v in diff)<0.001*len(diff) and max(diff)<=1
assert [frames[i][3] for i in (7,14,20,26)]==[1000,3484,6000,2609]
assert out.getvalue()==proc.stderr
