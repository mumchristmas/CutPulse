"""Compile both shared UI and native host adapter, then send real simulator taps."""
from pathlib import Path
import sys,subprocess
p=Path(__file__).resolve().parents[2]
sys.path.insert(0,str(p.parents[1]/'submodule/esp-mosaico-utils/mosaico-tools/tools/gsp-sim'))
from fetch_gspc import resolve_gspc,resolve_sim
g=p/'managed_components/espressif__esp-gsp'
case=sys.argv[1]
cmd=[sys.executable,str(g/'tools/sim_bridge/run.py'),'--project',str(p/'components/app_dashboard/host'),'--component-dir',str(g),'--gspc',str(resolve_gspc(gsp_root=g,project_dir=p)),'--host',str(resolve_sim(gsp_root=g)),'--build-dir',str(p/'build-sim'),'--headless','--scenario',str(p/f'tests/screen/{case}.json'),'--report-dir',str(p/f'evidence/ui/{case}'),'--overwrite-report']
if case=="management":
    # Destructive taps can only reach a disposable directory created here.
    import os, struct, tempfile, zlib
    with tempfile.TemporaryDirectory() as temp:
        jobs=Path(temp)/'synthetic'
        exe=Path(temp)/'fixture'
        subprocess.run(["cc","-std=gnu11","-Icomponents/app_metrics/include","tests/manual.c","-o",str(exe)],cwd=p,check=True)
        subprocess.run([str(exe),str(jobs)],check=True)
        b=bytearray((jobs/"00000001.wmj").read_bytes())
        for i in range(3,8):
            struct.pack_into("<I",b,4,i)
            struct.pack_into("<I",b,188,zlib.crc32(b[:188]))
            (jobs/f"{i:08}.wmj").write_bytes(b)
        before={f.name:f.read_bytes() for f in jobs.glob("*.wmj")}
        env={k:v for k,v in os.environ.items() if not k.startswith("WM_SIM_")}
        subprocess.run(cmd,cwd=p,check=True,env=dict(env,WM_SIM_JOBS=str(jobs)))
        assert {f.name:f.read_bytes() for f in jobs.glob("*.wmj")}=={"00000001.wmj":before["00000001.wmj"]}
        print("PASS management preserved exactly #1 after cross-page bulk and single delete")
else:
    sys.exit(subprocess.call(cmd,cwd=p))
