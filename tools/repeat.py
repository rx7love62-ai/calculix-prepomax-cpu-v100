"""Compare rounds on each implementation independently of comparison to stock."""
# SPDX-License-Identifier: GPL-2.0-only
import argparse, json
from pathlib import Path
from verify import fields, tables, read, require, MODELS, digest
def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--out',required=True,type=Path)
    a=p.parse_args()
    results=[]
    for model in MODELS:
        for mode in ('stock','cpu','v100'):
            dirs=[a.out/f'r{n:02}'/model/mode for n in (1,2)]
            x,y=[read(f/'run.json') for f in dirs]
            for k in ('model','mode','input_sha256','entry_sha256','threads_requested','versions'):
                require(x[k]==y[k],k)
            require(x['finished'] and y['finished'],'missing run')
            for row,d in zip((x,y),dirs):
                for ext,h in row['output_sha256'].items():
                    require(digest(d/('model.'+ext))==h,'changed result')
            with (dirs[0]/'model.frd').open('rb') as f,(dirs[1]/'model.frd').open('rb') as g:
                frd=fields(f,g)
            dat=tables(*(d/'model.dat' for d in dirs))
            ok=x['sta']==y['sta'] and [r[:5] for r in x['cvg']]==[r[:5] for r in y['cvg']]
            ok=ok and all(t['passed'] for t in list(frd.values())+list(dat.values()))
            results.append(dict(model=model,mode=mode,passed=ok,sta_equal=x['sta']==y['sta'],
                cvg_equal=x['cvg']==y['cvg'],frd=frd,dat=dat))
            print(model,mode,ok,flush=True)
    (a.out/'repeat.json').write_text(json.dumps(results,indent=2,allow_nan=False)+'\n')
    require(all(r['passed'] for r in results),'rounds differ')
if __name__=='__main__':main()

