"""Two reversed pairs on Flexure with the CPU repeat policy off and on, after timing."""
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import argparse, json, shutil, re
from run import V100, execute, environment, save
from verify import ROOT, digest, collect, fields, tables, read, require
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ('cpu','runs','out'):p.add_argument('--'+name,required=True,type=Path)
    a=p.parse_args()
    root=a.out.resolve()
    root.mkdir(parents=True,exist_ok=False)
    r=[]
    exe=a.cpu.resolve()
    dev=V100()
    try:
        for i,flag in enumerate(('off','on','on','off')):
            ref=a.runs/'r01/Flexure/stock'
            d=root/f'{i+1}-{flag}'
            d.mkdir()
            shutil.copyfile(ROOT/'models/Flexure.inp',d/'model.inp')
            env=environment('cpu',16)
            if flag=='off':env['CCX_CPU_SYMBOLIC']='off'
            metrics,trace=execute([str(exe),'-i','model'],d,env,dev,timeout=120)
            rec=dict(model='Flexure',mode='cpu',policy=flag,entry_sha256=digest(exe),
                     input_sha256=digest(d/'model.inp'),threads_requested=16,**metrics)
            collect(d,rec)
            require(rec['finished'],str(rec['errors']))
            stock=read(ref/'run.json')
            require(stock['input_sha256']==rec['input_sha256'] and stock['sta']==rec['sta'] and [x[:5] for x in stock['cvg']]==[x[:5] for x in rec['cvg']],'control history')
            with (ref/'model.frd').open('rb') as x,(d/'model.frd').open('rb') as y:frd=fields(x,y)
            dat=tables(ref/'model.dat',d/'model.dat')
            require(all(t['passed'] for t in list(frd.values())+list(dat.values())),'control accuracy')
            log=(d/'solver.log').read_text(errors='replace')
            phases={ph:len(re.findall(r'CPU_PARDISO (?:REPEAT_)?PHASE factor=\d+ phase='+ph+r' error=0\b',log)) for ph in ['11','22','33']}
            require(phases['22']==phases['33']==3 and phases['11']==(1 if flag=='on' else 3),'inspect policy')
            rec.update(phases=phases,frd=frd,dat=dat)
            r.append(rec)
            print(flag,rec['seconds'],phases,flush=True)
    finally:dev.close()
    save(root/'symbolic.json',r)
if __name__=='__main__':main()

