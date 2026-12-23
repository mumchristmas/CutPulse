"""Check a short excerpt in the triggered clip; retain only summary statistics."""
from mic import rpc
import math,struct,json
for t in (0.5,1.95,2.05,3.5):
    b=rpc(4,struct.pack('<BI',4,int(t*32000)))
    a=struct.unpack('<480h',b)
    def power(k):
        x=sum(v*math.cos(math.tau*i*k/480) for i,v in enumerate(a))
        y=sum(v*math.sin(math.tau*i*k/480) for i,v in enumerate(a))
        return (x*x+y*y)
    best=max(range(1,240),key=power)
    print(json.dumps(dict(t=t,dominant_hz=round(best*16000/480,1),rms_dbfs=round(10*math.log10(max(1,sum(x*x for x in a)/480)/2**30),2))))
