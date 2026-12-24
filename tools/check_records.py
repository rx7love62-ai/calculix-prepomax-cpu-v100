"""Recompute timing statistics and check the published hashes without a solver or GPU."""
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path
import csv, json, hashlib, math
from statistics import median
root=Path(__file__).resolve().parent.parent
def require(ok,why):
    if not ok:raise ValueError(why)
def digest(path):
    with path.open('rb') as stream:return hashlib.file_digest(stream,'sha256').hexdigest()
def data(name):return json.loads((root/name).read_bytes())
def records(name):
    with (root/'results'/name).open(encoding='utf8',newline='') as f:return list(csv.DictReader(f))
def main():
    ledger=(root/'SHA256SUMS.txt').read_text(encoding='utf8').splitlines()
    for line in ledger:
        h,name=line.split('  ',1)
        target=(root/name).resolve()
        require(target.is_relative_to(root) and digest(target)==h,name)
    print(len(ledger),'file digests matched')
    runs=data('results/results.json')['runs']
    builds=data('results/builds.json')
    entries={'stock':'ccx_2.24.exe','cpu':'CCX_CPU.exe','v100':'CCX_Auto.exe'}
    ref={k:v['sha256'] for k,v in data('models/inputs.json').items()}
    require(len(ref)==5,'models')
    for k,h in ref.items():require(digest(root/'models'/(k+'.inp'))==h,k)
    by={(r['model'],r['mode'],r['round']):r for r in runs}
    require(len(by)==len(runs)==30,'runs')
    for (m,k,i),r in by.items():
        require(r['finished'] and r['comparison']['passed'] and r['exit_code']==0 and not r['timed_out'],'incomplete')
        require(set(r['versions'])=={'2.24'} and r['threads_requested']==16,'configuration')
        require(builds[k][entries[k]]==r['entry_sha256'] and ref[m]==r['input_sha256'],'hash')
        trace=root/'results/traces'/f'r{i:02}-{m}-{k}.json'
        require(digest(trace)==r['trace_sha256'],'trace')
        observations=json.loads(trace.read_bytes())['rows']
        require(len(observations)==r['samples'] and all(t[0]>=0 for t in observations),'samples')
        require(r['peak_rss_mib']==max(t[1] for t in observations if t[1]!=None),'RSS')
        require(r['gpu']['peak_pct']==max(t[2] for t in observations if t[2]!=None),'device')
        if k=='stock':continue
        s=by[m,'stock',i]
        require(r['sta']==s['sta'] and [x[:5] for x in r['cvg']]==[x[:5] for x in s['cvg']],'history')
        require(math.isclose(r['comparison']['stock_over_time'],s['seconds']/r['seconds']),'pair')
        require(r['backward_errors'] and all(0<=e<=1e-9 for e in r['backward_errors']+r['componentwise_errors']),'linear check')
        for family in ('frd','dat'):
            for metric in r['comparison'][family].values():
                require(metric['passed'] and metric['max_abs']<=max(1e-5*metric['peak'],metric['floor']),'numeric summary')
    table=records('summary.csv')
    require(len({(t['model'],t['mode']) for t in table})==15,'summary')
    for t in table:
        m,k=t['model'],t['mode']
        v=[by[m,k,i]['seconds'] for i in (1,2)]
        ratio=[by[m,'stock',i]['seconds']/by[m,k,i]['seconds'] for i in (1,2)]
        require(float(t['median_s'])==median(v) and float(t['paired_median'])==median(ratio),'statistic')
    rpt=data('results/repeat.json')
    require(len(rpt)==15 and all(test['passed'] for test in rpt),'repeat')
    print('30 runs, 20 reference comparisons, 15 within-build repeats and 15 timing rows checked')
    print('This checks record consistency. Run verify.py on fresh solver output for independent field comparisons.')
if __name__=='__main__':main()

