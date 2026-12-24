"""Generate review tables and an allow-listed log summary from exactly two complete rounds."""
# SPDX-License-Identifier: GPL-2.0-only
import argparse, csv, json, shutil, re, math
from statistics import median
from pathlib import Path
from verify import digest, MODELS, read, require
MODES=['stock','cpu','v100']
def counts(log):
    def num(s):return len(re.findall(s,log,re.M))
    phases={p:num(r'^CPU_PARDISO (?:REPEAT_)?PHASE factor=\d+ phase='+p+r' error=0\b') for p in ('11','22','33')}
    return dict(phase11=phases['11'],phase22=phases['22'],phase33=phases['33'],
        mixed11=num(r'WALL_PHASE stage=11\b'),mixed22=num(r'WALL_PHASE stage=22\b'),mixed33=num(r'WALL_PHASE stage=33\b'),
        mixed_fallback=num('WALL_FALLBACK'),repeat_fallback=num('REPEAT_FALLBACK'),
        repeat_hits=num(r'REPEAT_PATTERN factor=\d+ reused=1\b'),
        solver_publications=[int(k) for k in re.findall(r'Verified result published\. Solves=(\d+)',log)],
        elements_used=sum(int(k) for k in re.findall(r'^\[CCX-elements\].*?\bconsumed=(\d+)',log,re.M)),
        results_used=sum(int(k) for k in re.findall(r'^\[CCX-results-GPU\].*?\bconsumed=(\d+)',log,re.M)),
        gpu_contact_commits=num(r'^\[CCX-contact-GPU\].*\bcommitted=1\b'),
        gpu_global_assembly=num(r'^\[CCX-global-assembly\].*\bresult=0\b'),
        gpu_symbolic=num(r'^\[CCX-GPU-symbolic\].*\bresult=0\b'))
def table(file,rows):
    with file.open('w',encoding='utf-8',newline='') as f:
        w=csv.DictWriter(f,fieldnames=list(rows[0]),lineterminator='\n')
        w.writeheader()
        w.writerows(rows)
def emit(file,x):file.write_text(json.dumps(x,indent=2,allow_nan=False)+'\n',encoding='utf8',newline='\n')
def err(r,field):
    vals=[t for k,t in r['comparison']['frd'].items() if k.endswith('.'+field)]
    return max(t['max_abs'] for t in vals),max((t['relative_to_peak'] for t in vals if t['relative_to_peak'] is not None),default=None)
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ['runs','out']:p.add_argument('--'+k,required=True,type=Path)
    a=p.parse_args()
    out=a.out
    out.mkdir(parents=True,exist_ok=True)
    src=read(a.runs/'results.json')
    data={(r['model'],r['mode'],r['round']):r for r in src['runs']}
    require(len(data)==len(src['runs'])==30,'incomplete table')
    rows=[]
    acc=[]
    ev=[]
    report=[]
    for model in MODELS:
        for mode in MODES:
            group=[data[(model,mode,i)] for i in (1,2)]
            ratios=[]
            times=[]
            for i,r in enumerate(group,1):
                d=a.runs/f'r{i:02}'/model/mode
                ident=dict(model=model,mode=mode,round=i)
                require(r['finished'] and r['comparison']['passed'] and r['versions'] and set(r['versions'])=={'2.24'},'execution or numerical check failed '+str(ident))
                require(r['threads_requested']==16 and r['entry_sha256']==group[0]['entry_sha256'],'different configuration')
                plain=read(d/'run.json')
                require(plain=={k:v for k,v in r.items() if k!='comparison'},'changed receipt')
                require(digest(d/'trace.json')==r['trace_sha256'] and digest(d/'solver.log')==r['log_sha256'],'changed evidence')
                tpath=out/'traces'/f'r{i:02}-{model}-{mode}.json'
                tpath.parent.mkdir(exist_ok=True)
                shutil.copyfile(d/'trace.json',tpath)
                g=r['gpu']
                times.append(r['seconds'])
                speed=data[model,'stock',i]['seconds']/r['seconds']
                ratios.append(speed)
                rows.append(dict(**ident,seconds=times[-1],paired_speedup=speed,cpu_seconds=r['cpu_seconds'],mean_cores=r['cpu_mean_cores'],peak_commit_mib=r['peak_commit_mib'],peak_sampled_rss_mib=r['peak_rss_mib'],v100_mean_pct=g['mean_pct'],v100_peak_pct=g['peak_pct'],v100_base_mib=g['before_mib'],v100_peak_mib=g['peak_mib'],iterations=r['iterations'],route=r['route']))
                log=(d/'solver.log').read_text(encoding='utf8',errors='replace')
                e=counts(log)
                if mode=='v100':
                    events=r['gpu_events']
                    require(events.get('job_started') and events.get('factor') and (events.get('fp64_solve_device') or events.get('fp64_solve_download')) and events.get('solve_verified'),'unverified direct path')
                    require('V100' in g['device'] and g['peak_pct']>0,'GPU telemetry')
                if mode!='stock':
                    c=r['comparison']
                    require(abs(c['stock_over_time']-speed)<1e-10,'speedup error')
                    disp,dr=err(r,'DISP')
                    stress,sr=err(r,'STRESS')
                    cv=c['cvg_monitors'].get('force_residual_pct',{})
                    acc.append(dict(**ident,values=c['scalars'],max_abs_U=disp,max_U_over_peak=dr,max_abs_S=stress,max_S_over_peak=sr,
                        iterations=r['iterations'],sta=c['sta_equal'],cvg_ids=c['cvg_history_equal'],max_force_monitor_delta_pp=cv.get('max_abs_delta'),
                        last_force_pct=cv.get('candidate_last'),solves=r['verified_solves'],max_backward=max(r['backward_errors']),max_componentwise=max(r['componentwise_errors'],default=None)))
                ev.append(dict(**ident,**e))
            report.append(dict(model=model,mode=mode,r1=times[0],r2=times[1],median_s=median(times),paired_median=median(ratios),min_x=min(ratios),max_x=max(ratios),spread_pct=100*(max(times)-min(times))/median(times)))
    table(out/'measurements.csv',rows)
    table(out/'accuracy.csv',acc)
    table(out/'summary.csv',report)
    emit(out/'path-counts.json',ev)
    emit(out/'results.json',src)
    for r in report:print(r['model'],r['mode'],round(r['median_s'],3),round(r['paired_median'],3))
if __name__=='__main__':main()

