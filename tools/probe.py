"""Post-timing diagnostic on two smaller decks. Link a new observer, keep timing builds intact."""
# SPDX-License-Identifier: GPL-2.0-only
import argparse, json, os, shutil, subprocess
from pathlib import Path
from run import environment
from verify import ROOT, digest, fields, tables, require, history
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for name in ['build','toolchain','runs','out']:
        p.add_argument('--'+name,type=Path,required=True)
    args=p.parse_args()
    build,tc,runs,out=[k.resolve() for k in (args.build,args.toolchain,args.runs,args.out)]
    out.mkdir(parents=True,exist_ok=False)
    env=environment('stock',16)
    env['PATH']=str(tc/'bin')+os.pathsep+env['PATH']
    source=Path(__file__).with_name('residual.c').resolve()
    subprocess.run([tc/'bin/gcc.exe','-std=c11','-O2','-ffp-contract=off','-c',source,'-o','observer.o'],cwd=out,env=env,check=True)
    exe=out/'observer.exe'
    subprocess.run([tc/'bin/gfortran.exe','-fopenmp','-Wl,-s,--no-insert-timestamp,--wrap=pardiso_','-o',exe,'observer.o',build/'ccx_2.24.c.o',build/'ccx.a',build/'libccxmkl.a','-L'+str(tc/'lib'),'-lspoolesMT','-lspooles','-larpack','-lopenblas','-lwinpthread','-lgomp','-lquadmath','-lm'],cwd=out,env=env,check=True)
    for q in (build/'bin').glob('*.dll'):shutil.copy2(q,out)
    data={}
    for name in ('Flexure','Plate'):
        ref=runs/'r01'/name/'stock'
        d=out/name
        d.mkdir()
        shutil.copyfile(ROOT/'models'/(name+'.inp'),d/'model.inp')
        require(digest(ref/'model.inp')==digest(d/'model.inp'),'model changed')
        with (d/'observer.log').open('wb') as f:
            subprocess.run([exe,'-i','model'],cwd=d,env=env,stdout=f,stderr=subprocess.STDOUT,timeout=180,check=True)
        log=(d/'observer.log').read_text(errors='replace')
        vals=[{k:float(v) for k,v in (term.split('=') for term in line.split()[1:])} for line in log.splitlines() if line.startswith('REFERENCE_CHECK ')]
        its=history(d,name)["iterations"]
        require(len(vals)==its and all(0<=v['eta']<=1e-9 for v in vals) and 'Job finished' in log,'linear check failed')
        require(history(d,name)==history(ref,name),'diagnostic changed the convergence history')
        with (ref/'model.frd').open('rb') as x,(d/'model.frd').open('rb') as y: frd=fields(x,y)
        dat=tables(ref/'model.dat',d/'model.dat')
        require(all(t['passed'] for t in list(frd.values())+list(dat.values())),'diagnostic changed results')
        data[name]=dict(checks=vals,history_match=True,frd=frd,dat=dat)
        print(name,its,max(v['eta'] for v in vals))
    (out/'reference-residuals.json').write_text(json.dumps(data,indent=2)+'\n')
if __name__=='__main__':main()


