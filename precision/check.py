# SPDX-License-Identifier: GPL-2.0-only
"""Recalculate statistics from saved comparisons. No solver is run."""
from pathlib import Path
from statistics import median
import csv, hashlib, json, math
p=Path(__file__).resolve().parent

def check(ok,msg):
    if not ok:
        raise ValueError(msg)

def read(name):
    with (p/name).open(encoding='utf8',newline='') as f:
        return list(csv.DictReader(f))

def verify():
    for line in (p.parent/'SHA256SUMS.txt').read_text(encoding='utf8').splitlines():
        sha,name=line.split('  ',1)
        target=(p.parent/name).resolve()
        check(target.is_relative_to(p.parent),'ledger path')
        with target.open('rb') as f:
            check(hashlib.file_digest(f,'sha256').hexdigest()==sha,name)
    def key(r):return r['model'],int(r['rep']),r['mode']
    raw=read('trials.csv')
    hashes=json.loads((p/'output_hashes.json').read_bytes())['runs']
    meta={key(r):r for r in hashes}
    decks=json.loads((p/'inputs.json').read_bytes())
    decks.update({k:v['sha256'] for k,v in json.loads((p.parent/'models/inputs.json').read_bytes()).items()})
    check(len(raw)==len(meta)==len(hashes)==len({key(r) for r in raw})==57,'trial count')
    check(set(r['model'] for r in raw)==set(decks) and len(decks)==34,'decks')
    for r in raw:
        t=meta[key(r)]
        check(t['input']==decks[r['model']] and t['checked_scalars']==int(r['values']),'input or count')
        check(t['sta_equal'] and t['cvg_history_equal'] and r['passed']==r['cvg_identical']=='True','history or output')
        check(0<=float(r['backward'])<=1e-9 and int(r['verified'])>0,'residual')
        if r['reason']=='projected_bending':
            direct=float(r['amplification'])>=2**21 and float(r['ritz'])<=2**-20
            check(r['decision']==('fp64' if direct else 'mixed'),'decision')
    auto=[r for r in raw if r['mode']=='select']
    check(len(auto)==39 and sum(r['decision']=='fp64' for r in auto)==21,'auto count')
    check({r['model'] for r in auto if int(r['fallback'])}=={'Hollow','Rod120'},'retry list')
    for k in ('U_pct','S_pct','backward'):
        print('Auto maximum',k,max(float(r[k]) for r in auto))
    table=read('summary.csv')
    check(len(table)==len(decks) and {t['model'] for t in table}==set(decks),'summary')
    for t in table:
        subset=[r for r in raw if r['model']==t['model']]
        for mode in ('fixed','select'):
            seq=[float(r['seconds']) for r in subset if r['mode']==mode]
            check(len(seq)==int(t[mode+'_n']),'repeat count')
            if t['series']=='serial':
                check(all(r['timing']=='serial' for r in subset) and math.isclose(median(seq),float(t[mode+'_s'])),'median')
        if t['series']=='serial':
            rate=100*(1-float(t['select_s'])/float(t['fixed_s']))
            check(math.isclose(rate,float(t['reduction_pct']),abs_tol=1e-8),'saving')
            if int(t['fixed_n'])>1:print(t['model'],'time saved',round(rate,2),'%')
    for mode in ('fixed','select'):
        more=[r for r in raw if r['group']=='unseen' and r['mode']==mode]
        check(len(more)==10,'shape count')
        print('Ten shapes',mode,sum(float(r['seconds']) for r in more),'s, retries',sum(int(r['fallback']) for r in more))
    for name,n in (('quick_pairs.json',3),('rebuild_pairs.json',6)):
        pairs=json.loads((p/name).read_bytes())
        check(len(pairs)==n,'pair count')
        for row in pairs:
            check(row['fixed']['model']==row['auto']['model'],'pair names')
            for mode in ('fixed','auto'):
                check(0<=row[mode]['backward_error']<=1e-9 and row[mode]['seconds']>0,'smoke run')
            for field in ('DISP','STRESS','FORC','RF'):
                d=row['comparison'][field]
                check(d['count'] and d['max_abs']<=max(d['peak']*1e-5,1e-8 if field=='FORC' else 1e-10),'paired output')
    print('PASS. Saved records only. Run the solver for independent evidence.')

if __name__=='__main__':verify()
