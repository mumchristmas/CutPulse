"""Observe the board mic through USB. Optional quiet test tone via default Mac output."""
import base64,json,pathlib,struct,subprocess,sys,wave,time,math,tempfile,statistics
root=pathlib.Path(__file__).resolve().parents[1]
def rpc(method,data=b''):
    args=[sys.executable,'mosaico.py','iris','rpc','100',str(method),'--project','projects/wm100','--device-id',sys.argv[1],'--json']
    if data:args+=['--payload-hex',data.hex()]
    j=json.loads(subprocess.check_output(args,cwd=root.parents[1]))
    return base64.b64decode(j['response']['payload_base64'])
if __name__=='__main__':
    print(rpc(1))
    event='--event' in sys.argv
    if '--tone' in sys.argv or event:
        time.sleep(2)
        with tempfile.TemporaryDirectory() as tmp:
            p=tmp+'/tone.wav'
            with wave.open(p,'w') as w:
                w.setparams((1,2,16000,0,'NONE',''))
                w.writeframes(b''.join(struct.pack('<h',round((12100 if event else 4400)*math.sin(math.tau*1000*i/16000)*min(1,i/320,((7999 if event else 15999)-i)/320))) for i in range(8000 if event else 16000)))
            subprocess.run(['afplay',p],check=True)
    for i in range(12):
        time.sleep(1)
        status=rpc(2).decode()
        if 'blocks=80 ' in status:break
    print(status)
    raw=rpc(3)
    assert len(raw)==960
    rows=list(struct.iter_unpack('<6h',raw))
    db=[x[0]/10 for x in rows]
    summary=dict(status=status,median_dbfs=statistics.median(db),max_dbfs=max(db),peak=max(x[2] for x in rows),clips=sum(x[5] for x in rows),matching_levels=all(x[0]==x[1] and x[2]==x[3] for x in rows),seconds_peak=[max(db[i:i+10]) for i in range(0,80,10)])
    print(summary)
    (root/'evidence'/('event.json' if event else 'tone.json' if '--tone' in sys.argv else 'ambient.json')).write_text(json.dumps(dict(summary=summary,blocks=rows),indent=2))
