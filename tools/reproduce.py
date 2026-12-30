# SPDX-License-Identifier: GPL-2.0-only
"""Time the stock and patched 2.24 Windows builds on the same inputs."""
import argparse
import json
import math
from pathlib import Path, PurePosixPath
import re
import shutil
from statistics import median
import subprocess
import sys
import tarfile
import time
import os

sys.path.insert(0,str(Path(__file__).resolve().parent))
from setup import clean_environment, digest, fetch, require


CASES = ('contact8','contact9','friction1','hueeber1_mortar','ring3')
OFFICIAL = CASES + ('changefric','contact15','contact16')
ALL_CASES = OFFICIAL + ('contact8_extra','slide_pattern')
FEATURED = {'changefric': 'c3434b07c63f1c4477f80040f0243d20e3a8b0ccff26f54c6f61ea710e845f4a', 'contact16': '463cdd7909859c06ab2f211ea623f7fb73c02a49c5d4b38eed71083691eaa7dd', 'contact15': 'adf5306613190ae3324e2f860c4b3b01b47cadd5d9eb77e67260d5ea923352eb', 'contact8_extra': '503620a3ce0ebe0e271cbd3ffd3f3fb7f9484be82081d8db155492b8f418437b'}
TESTS_URL = 'https://www.dhondt.de/ccx_2.24.test.tar.bz2'
TESTS_SHA = '788bfafbfd2bf334af567b317decdd528129ecdcf7036a070cfd39076631531d'
SLIDE_SHA = '6e466be64e7bf0fe2a5c93daadfca351bfb41b19c0806bfadf170232882f7990'


def deck_files(archive, cases, folder):
    needed = set(cases).intersection(OFFICIAL)
    if 'contact8_extra' in cases:
        needed.add('contact8')
    prefix = PurePosixPath('CalculiX/ccx_2.24/test')
    if not needed:
        return
    with tarfile.open(archive,'r:bz2') as f:
        for member in f:
            name = PurePosixPath(member.name)
            if (member.isfile() and name.parent==prefix and name.suffix=='.inp' and name.stem in needed):
                with f.extractfile(member) as reader, (folder/name.name).open('xb') as writer:
                    shutil.copyfileobj(reader,writer)
                needed.remove(name.stem)
                if not needed:
                    if 'contact8_extra' in cases:
                        base = (folder/'contact8.inp').read_bytes()
                        require(base.count(b'*END STEP') == 1,'Unexpected contact8 layout')
                        extra = b'*NODE FILE,FREQUENCY=1\nU,NT\n*EL FILE,FREQUENCY=1\nS\n'
                        (folder/'contact8_extra.inp').write_bytes(base.replace(b'*END STEP', extra+b'*END STEP'))
                    for case in cases:
                        if case in FEATURED:
                            require(digest(folder/(case+'.inp'))==FEATURED[case], 'Unexpected input for '+case)
                    return
    raise ValueError('Missing official example: '+', '.join(sorted(needed)))


def numeric(tokens):
    try:
        return [float(x.replace('D','E').replace('d','e')) for x in tokens]
    except ValueError:
        return None


def equal_values(x,y):
    return len(x)==len(y) and all(math.isfinite(a) and math.isfinite(b)
             and abs(a-b)<=max(1e-8,1e-5*abs(a)) for a,b in zip(x,y))


def data_compare(a,b):
    left=[' '.join(x.split()) for x in a.read_text(encoding='ascii').splitlines() if x.strip()]
    right=[' '.join(x.split()) for x in b.read_text(encoding='ascii').splitlines() if x.strip()]
    require(len(left)==len(right),'DAT record count')
    count=0
    for x,y in zip(left,right):
        vx,vy = numeric(x.split()),numeric(y.split())
        if vx is None or vy is None:
            require(x==y,'DAT label, increment or time')
        else:
            require(equal_values(vx,vy),'DAT numerical disagreement')
            count+=len(vx)
    return count


def frd_compare(a,b):
    markers=(b'1UDATE',b'1UTIME',b'1UHOST',b'1UCOMPILETIME')

    def records(path):
        with path.open('rb') as f:
            for line in f:
                if not line.lstrip().startswith(markers):
                    yield line.rstrip()

    count=0
    field=False
    for x,y in zip(records(a),records(b),strict=True):
        if x.lstrip().startswith(b'-4 '):
            field=True
        if x == b' -3':
            field=False
        if field and x[:3]==b' -1' and y[:3]==b' -1':
            require(x[:13]==y[:13] and (len(x)-13)%12==0 and (len(y)-13)%12==0,'FRD field shape')
            vx=numeric([x[i:i+12].decode('ascii') for i in range(13,len(x),12)])
            vy=numeric([y[i:i+12].decode('ascii') for i in range(13,len(y),12)])
            require(vx is not None and vy is not None and equal_values(vx,vy),'FRD values')
            count+=len(vx)
        else:
            require(x==y,'FRD metadata, connectivity or time')
    return count


def rows(path):
    return [v.split() for v in path.read_text(encoding='ascii').splitlines()
            if v.split() and v.split()[0].isdigit()]


def compare(case,stock,auto):
    steps=[rows(p/(case+'.sta')) for p in (stock,auto)]
    explicit = case in ('contact15','contact16')
    if explicit:
        for p in (stock,auto):
            require(b'*DYNAMIC,EXPLICIT' in (p/(case+'.inp')).read_bytes() and
                    'Explicit time integration' in (p/'solver.log').read_text(errors='replace'),
                    'Expected an explicit integration run')
    require((explicit or steps[0]) and steps[0]==steps[1],'Increment history differs')
    conv=[rows(p/(case+'.cvg')) for p in (stock,auto)]
    require([v[:5] for v in conv[0]]==[v[:5] for v in conv[1]],
            'Nonlinear iteration or active contact differs')
    dat = data_compare(stock/(case+'.dat'),auto/(case+'.dat'))
    frd = frd_compare(stock/(case+'.frd'),auto/(case+'.frd'))
    require(dat+frd>0,'No numerical results')
    if case in FEATURED:
        expected = {'changefric':(0,9600),'contact15':(800,200),'contact16':(800,200)}
        if case in expected:
            require((dat,frd)==expected[case], 'Unexpected DAT or FRD field count for '+case)
    return {'increments':len(steps[0]),'iterations':sum(int(x[3]) for x in steps[0]),
            'dat_values':dat,'frd_values':frd}


def run(case,mode,exe,deck,folder,threads):
    folder.mkdir(parents=True,exist_ok=False)
    shutil.copyfile(deck,folder/(case+'.inp'))
    env=clean_environment()
    env.update(OMP_NUM_THREADS=str(threads), MKL_NUM_THREADS=str(threads),
               CCX_NPROC_EQUATION_SOLVER=str(threads), OPENBLAS_NUM_THREADS='1',
               CUDA_VISIBLE_DEVICES='-1', PASTIX_GPU='0')
    with (folder/'solver.log').open('xb') as log:
        start = time.perf_counter()
        p = subprocess.run([exe,'-i',case],cwd=folder,env=env,stdout=log,
                           stderr=subprocess.STDOUT,stdin=subprocess.DEVNULL,timeout=180)
        seconds = time.perf_counter()-start
    log=(folder/'solver.log').read_text(encoding='utf8',errors='replace')
    require(p.returncode==0 and 'CalculiX Version 2.24' in log and 'Job finished' in log
            and '*ERROR' not in log.upper(),'Incomplete solve: '+str(folder))
    return {'mode':mode,'seconds':seconds,'exit_code':p.returncode}


def main():
    args=argparse.ArgumentParser(description=__doc__)
    args.add_argument('--benchmark',action='store_true',help=argparse.SUPPRESS)
    args.add_argument('--build',required=True,type=Path)
    args.add_argument('--cache',type=Path,default=Path(os.environ.get('CCX224_CACHE',
                        Path(os.environ['LOCALAPPDATA'])/'CCX224-Auto'/'cache')))
    args.add_argument('--offline',action='store_true')
    args.add_argument('--slide',type=Path,help='Original slide_pattern.inp provided by octavianS')
    args.add_argument('--out',type=Path)
    args.add_argument('--rounds',type=int,default=3)
    args.add_argument('--threads',type=int,default=16)
    args.add_argument('--cases',nargs='+',choices=ALL_CASES)
    a=args.parse_args()
    cases=a.cases or (ALL_CASES if a.slide else CASES)
    require(len(cases)==len(set(cases)) and 1<=a.rounds<=10 and 1<=a.threads<=64,
            'Choose unique cases, 1 to 10 repetitions and 1 to 64 threads')
    if 'slide_pattern' in cases:
        require(a.slide and a.slide.is_file(), 'Provide the original forum deck using --slide')
        require(digest(a.slide) == SLIDE_SHA, 'slide_pattern.inp differs from the tested file')
    build=a.build.resolve(strict=True)
    solver=build/'solver'
    executables={'stock':solver/'ccx_2.24.exe','auto':solver/'ccx-auto-launch.exe'}
    require(all(p.is_file() for p in executables.values()),'Use the location printed by setup')
    a.cache.mkdir(parents=True,exist_ok=True)
    out=(a.out or build/('forum-benchmark-'+time.strftime('%Y%m%d-%H%M%S'))).resolve()
    out.mkdir(parents=True,exist_ok=False)
    inputs=out/'inputs'
    inputs.mkdir()
    if any(case in OFFICIAL or case=='contact8_extra' for case in cases):
        archive=fetch((TESTS_URL,),TESTS_SHA,a.cache.resolve(),a.offline)
        deck_files(archive,cases,inputs)
    if 'slide_pattern' in cases:
        shutil.copyfile(a.slide,inputs/'slide_pattern.inp')
    result={'threads':a.threads,'rounds':a.rounds,
            'solver_hash':digest(solver/'ccx_2.24_auto.exe'),
            'launcher_hash':digest(executables['auto']),
            'stock_hash':digest(executables['stock']),
            'input_hashes':{name:digest(inputs/(name+'.inp')) for name in cases},
            'pairs':[]}
    for rep in range(1,a.rounds+1):
        for index,case in enumerate(cases):
            base=out/f'r{rep:02}'/case
            order=('auto','stock') if (rep+index)%2 else ('stock','auto')
            pair={'case':case,'round':rep}
            for mode in order:
                pair[mode]=run(case,mode,executables[mode],inputs/(case+'.inp'),base/mode,a.threads)
            pair['results']=compare(case,base/'stock',base/'auto')
            result['pairs'].append(pair)
            (out/'measurements.json').write_text(json.dumps(result,indent=2)+'\n',encoding='ascii')
            print(f"{rep} {case}: {pair['stock']['seconds']:.3f} s to {pair['auto']['seconds']:.3f} s",flush=True)
    for case in cases:
        values=[median([r[mode]['seconds'] for r in result['pairs'] if r['case']==case])
                for mode in ('stock','auto')]
        print(f'{case:18} {values[0]:.3f} s to {values[1]:.3f} s ({values[0]/values[1]:.2f}x)',flush=True)
    print('Validated paired results:',out/'measurements.json')


if __name__=='__main__':
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as exc:
        sys.exit('Benchmark stopped: '+str(exc))

