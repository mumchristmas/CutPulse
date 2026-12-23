"""Regenerate just the numeric F samples for the same 90 s demo as demo.inc."""
import json,sys,pathlib
p=pathlib.Path(sys.argv[1])
f=next((p/'WM-100采集记录').glob('*翻面*/*.jsonl'))
bins=[-1]*900
for line in f.open():
 j=json.loads(line)
 if j.get('event')!='sample':continue
 t=int(j['elapsed_s']*10)-27000
 if t<0:continue
 if t>=900:break
 bins[t]=int(j['response']['data']['feed'])
assert max(bins)>0 and len(bins)==900
out=pathlib.Path(__file__).resolve().parents[2]/'evidence/local/demo_feed.inc'
out.parent.mkdir(exist_ok=True,parents=True)
with out.open('w') as f:
 print('/* 100 ms latest feed. -1 is an empty bucket. */',file=f)
 for k in range(0,900,5):print('{'+','.join(map(str,bins[k:k+5]))+'},',file=f)
print('F peak',max(bins),'valid',sum(v>=0 for v in bins))
