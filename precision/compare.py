# SPDX-License-Identifier: GPL-2.0-only
"""Run paired preview tests. Fixed = same solver with the precheck disabled."""
from pathlib import Path
from statistics import median
import argparse, itertools, json, math, os, re, shutil, subprocess, sys, time
sys.path.insert(0,str(Path(__file__).resolve().parent))
import make_inputs

def require(ok,why):
    if not ok:
        raise ValueError(why)

def run(exe,deck,folder,mode):
    folder.mkdir(parents=True)
    shutil.copyfile(deck,folder/'model.inp')
    env={k:v for k,v in os.environ.items() if not k.upper().startswith(
        ('CCX_','OMP_','MKL_','PASTIX_','OPENBLAS_','KMP_','CUDA_VISIBLE_DEVICES'))}
    env.update(OMP_NUM_THREADS='16',MKL_NUM_THREADS='16',OPENBLAS_NUM_THREADS='1',
               CUDA_VISIBLE_DEVICES='-1',PASTIX_GPU='0',CCX_GPU_MODE='cpu',CCX_CPU_GLOBAL='on',
               CCX_CPU_ADAPTIVE='auto',CCX_CPU_CONTACT_TRIAL='off',CCX_CPU_BLOCK_FP64='off',
               CCX_CPU_PRECISION=mode, CCX_CPU_WALL='auto')
    path=folder/'solver.log'
    with path.open('wb') as log:
        start=time.perf_counter()
        p=subprocess.run([exe,'-i','model'],cwd=folder,stdout=log,stderr=subprocess.STDOUT,env=env)
        seconds=time.perf_counter()-start
    text=path.read_text(encoding='utf8',errors='replace')
    require(p.returncode==0 and all(s in text for s in
        ['CalculiX Version 2.24','Job finished','[CPU] Verified result published.']),
        'No verified CPU solution. Inspect '+str(path))
    errors=[float(s) for s in re.findall(r'CPU_PARDISO VERIFIED[^\r\n]*?backward_error=(\S+)',text)]
    require(len(errors)==1 and 0<=errors[0]<=1e-9, 'Residual guard failed: '+str(path))
    pick=re.findall(r'PRECISION_PRECHECK decision=(\w+) reason=(\w+)',text)
    require(len(pick)<=1 and (not pick or mode=='auto'), 'Unexpected selector count')
    decision,reason=pick[0] if pick else ('disabled' if mode=='fixed' else 'skipped','no_precheck')
    row=dict(model=deck.stem,mode=mode,seconds=seconds,decision=decision,reason=reason,
             backward_error=errors[0],retries=text.count('CPU_PARDISO WALL_FALLBACK'))
    print(f"{deck.stem:14} {mode:6} {seconds:8.3f} s  {decision:9}  {reason}  retries={row['retries']}",flush=True)
    return row

FIELDS={'DISP':3,'STRESS':6,'FORC':3}
def output(folder):
    field=None
    with (folder/'model.frd').open('rb') as src:
        for line in src:
            if line.startswith(b' -4'):
                field=line.split()[1].decode()
            elif line.startswith(b' -3'):
                field=None
            elif field in FIELDS and line.startswith(b' -1'):
                data=line[13:].rstrip(b'\r\n')
                require(len(data)==12*FIELDS[field], 'Unexpected FRD field width')
                yield field,int(line[3:13]),tuple(float(data[i:i+12]) for i in range(0,len(data),12))
    words=(folder/'model.dat').read_text().strip().splitlines()
    require('total force' in words[-3].lower() and len(words[-1].split())==3,'Missing reaction')
    yield 'RF',0,tuple(map(float,words[-1].split()))

def compare(a,b):
    out={k:dict(count=0,peak=0,max_abs=0) for k in (*FIELDS,'RF')}
    for left,right in itertools.zip_longest(output(a),output(b)):
        require(left and right and left[:2]==right[:2],'Field or node mismatch')
        bucket=out[left[0]]
        for x,y in zip(left[2],right[2],strict=True):
            require(math.isfinite(x) and math.isfinite(y),'Nonfinite output')
            bucket['count']+=1
            bucket['peak']=max(bucket['peak'],abs(x))
            bucket['max_abs']=max(bucket['max_abs'],abs(x-y))
    for name,r in out.items():
        require(r['count'] and r['max_abs']<=max(1e-8 if name=='FORC' else 1e-10,1e-5*r['peak']),
                f'{name} mismatch: {r}')
    require(out['DISP']['peak']>0 and out['STRESS']['peak']>0 and
            out['DISP']['count']==out['FORC']['count']==out['STRESS']['count']//2,'Incomplete fields')
    for suffix in ['sta','cvg']:
        x,y=[(f/('model.'+suffix)).read_bytes() for f in [a,b]]
        require(x and x==y,'Changed increment or convergence record')
    return out

def benchmark(exe,out,models,repeats):
    require(exe.is_file() and not out.exists(),'Use the CPU launcher and a fresh result folder')
    make_inputs.make(out/'inputs',models)
    rows=[]
    lines=['Wall time includes solver startup through exit. Median seconds, fixed -> auto.',
           'Numerical checks here compare the two CPU modes. No stock run is implied.']
    for name in models:
        times={'auto':[],'fixed':[]}
        for i in range(repeats):
            work=out/name/str(i+1)
            pair={}
            for mode in (('fixed','auto') if i%2==0 else ('auto','fixed')):
                row=run(exe,out/'inputs'/(name+'.inp'),work/mode,mode)
                times[mode].append(row['seconds'])
                pair[mode]=row
            pair['comparison']=compare(work/'fixed',work/'auto')
            rows.append(pair)
        a,b=[median(times[m]) for m in ['fixed','auto']]
        choices=', '.join(r['auto']['decision'] for r in rows if r['auto']['model']==name)
        lines.append(f'{name:14} {a:.3f} -> {b:.3f} s   time saved {100*(1-b/a):+.2f}%   auto: {choices}')
    lines.append('PASS: paired displacement, stress, force, total reaction, history and residual checks.')
    if any(p['auto']['decision']=='skipped' or p['auto']['reason']=='headroom' for p in rows):
        lines.append('NOTE: Some checks were skipped. Inspect solver.log for memory or eligibility constraints.')
    text='\n'.join(lines)+'\n'
    print(text)
    (out/'report.txt').write_text(text,encoding='utf8')
    (out/'pairs.json').write_text(json.dumps(rows,indent=2)+'\n',encoding='utf8')

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--exe',type=Path,required=True)
    p.add_argument('--out',type=Path,required=True)
    p.add_argument('--repeats',type=int,choices=range(1,8),default=3)
    p.add_argument('--models',nargs='+',choices=sorted(json.loads(Path(__file__).with_name('inputs.json').read_bytes())),
                   default=['LongBend','WideBend'])
    a=p.parse_args()
    benchmark(a.exe.resolve(),a.out.resolve(),a.models,a.repeats)
