"""Check an affine C3D10 solution on a locally built V100 solver."""
# SPDX-License-Identifier: GPL-2.0-only
from pathlib import Path as P
import json, re, hashlib, math
import argparse,os,subprocess,shutil
if not __debug__: raise SystemExit("Run without Python optimization")
p=argparse.ArgumentParser(description=__doc__)
p.add_argument('--build',type=P,required=True)
p.add_argument('--work',type=P,required=True)
p.add_argument('--solver',type=P,required=True)
a=p.parse_args()
w=a.work.resolve()
out=a.build.resolve()
w.mkdir(parents=True,exist_ok=False)
shutil.copyfile(P(__file__).resolve().parent.parent/'examples/TET.inp',w/'TET.inp')
env={k:v for k,v in os.environ.items() if not k.upper().startswith(('CCX_','OMP_','MKL_','OPENBLAS_','CUDA_VISIBLE_DEVICES'))}
env.update(TEMP=str(w),TMP=str(w),OMP_NUM_THREADS='1',OPENBLAS_NUM_THREADS='1',CCX_CONTACT_THREADS='1')
with (w/'gpu.txt').open('wb') as f:
    subprocess.run([a.solver.resolve(),'TET'],cwd=w,env=env,stdout=f,stderr=subprocess.STDOUT,check=True,timeout=90)
payload=out/'payload'
if a.solver.resolve().read_bytes()!=(payload/'SolverV100/CCX_Auto.exe').read_bytes(): raise ValueError('wrong GPU build')
report={}
d1=(w/'TET.dat').read_text(encoding='ascii').split(' displacements (vx,vy,vz)')[1]
u,stress=d1.split(' stresses (elem, integ.pnt.,sxx,syy,szz,sxy,sxz,syz)')
du={int(t[0]):list(map(float,t[1:])) for t in map(str.split,u.splitlines()) if len(t)==4 and t[0].isdigit()}
sig={int(t[1]):list(map(float,t[2:])) for t in map(str.split,stress.splitlines()) if len(t)==8 and t[0]=='1'}
nodes={int(t[0]):list(map(float,t[1:])) for t in [line.split(',') for line in (w/'TET.inp').read_text().split('*NODE,NSET=NALL')[1].split('*ELEMENT')[0].strip().splitlines()]}
frd=(w/'TET.frd').read_text(encoding='ascii')
def result(name,nc):
    data=frd.split(' -4  '+name)[1].split(' -3\n')[0].splitlines()
    return {int(l[3:13]):[float(l[13+i*12:25+i*12]) for i in range(nc)] for l in data if l.startswith(' -1')}
fu,fs=result('DISP',3),result('STRESS',6)
assert '1UVERSION           Version 2.24' in frd
assert set(du)==set(fu)==set(fs)==set(nodes)==set(range(1,11))
assert set(sig)==set(range(1,5))
for q in (du,fu,fs,sig):assert all(math.isfinite(x) for v in q.values() for x in v)
expected={i:[-0.00075*x,-0.00075*y,0.003*z] for i,(x,y,z) in nodes.items()}
def delta(observed,expected):return max(abs(t-x) for i,v in observed.items() for t,x in zip(v,expected[i],strict=True))
assert delta(du,expected)==delta(fu,expected)==0.
ds=delta(sig,{i:[0.,0.,3.,0.,0.,0.] for i in sig})
s=1.92705-3*0.30902
dfs=delta(fs,{i:[0.,0.,3*s,0.,0.,0.] for i in fs})
assert ds<1e-12 and dfs<1e-12
report['accuracy']={'nodes':len(du),'integration_points':len(sig),'nodal_displacement_DAT_peak_abs':delta(du,expected),'nodal_displacement_FRD_peak_abs':delta(fu,expected),'stress_DAT_peak_abs':ds,'stress_FRD_extrapolated_peak_abs':dfs,'stress_FRD_szz':fs[1][2],'stress_DAT_szz':sig[1][2],'C3D10_extrapolation_row_sum':s}
events=[json.loads(line) for line in (w/'TET.gpu.jsonl').read_text().splitlines()]
assert events[0]['ccx_version']=='2.24' and events[0]['target']=='V100'
record={v['event']:v for v in events}
assert 'v100_factor_total' in record and 'fp64_solve_device' in record
assert 0<=record['solve_verified']['backward_error']<=1e-11 and 0<=record['componentwise_verified']['backward_error']<=1e-11
assert 'fatal' not in record
log=(w/'gpu.txt').read_text(encoding='ascii')
assert 'Job finished' in log and 'CalculiX Version 2.24,' in log
assert 'operation=assembly elements=1 result=0' in log and 'path=gpu' in log
report['gpu']={'normwise':record['solve_verified']['backward_error'],'componentwise':record['componentwise_verified']['backward_error'],'assembly':log.count('[CCX-elements] operation=assembly '),'results':log.count('[CCX-elements] operation=results '),'error':log.count('[CCX-error-GPU] elements=1 nodes=10 backend=0 path=gpu')}
def digest(f):
    with f.open('rb') as fd:return hashlib.file_digest(fd,'sha256').hexdigest()
staged={name:h for h,name in (l.split('  ') for l in (out/'payload.sha256').read_text().splitlines())}
assert len(staged)==17 and all(digest(payload/k)==h for k,h in staged.items())
built=json.loads((out/'corebuild/build_result.json').read_text())
assert built['exe_sha256']==staged['SolverV100/runtime/ccx_gpu_core.exe']
assert len(built['source_sha256'])==1190
report['build']={'checked_files':len(staged),'units':len(built['source_sha256']),'core_sha256':built['exe_sha256'],'input_sha256':digest(w/'TET.inp')}
(w/'verification.json').write_text(json.dumps(report,indent=2),encoding='utf-8')
print(json.dumps(report,indent=2))

