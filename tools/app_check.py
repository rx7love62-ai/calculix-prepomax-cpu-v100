"""Check the three locally built solvers through the PrePoMax 3.0.0 Python interface."""
# SPDX-License-Identifier: GPL-2.0-only
import argparse,os,sys,json,shutil,hashlib,struct,subprocess,re
from pathlib import Path
HERE=Path(__file__).resolve().parent
EXE={'stock':'SolverStock/ccx_2.24.exe','cpu':'SolverCPU/CCX_CPU.exe','v100':'SolverV100/CCX_Auto.exe'}
def sha(p): return hashlib.sha256(p.read_bytes()).hexdigest()
def profile(folder,mode):
    for k,v in json.loads((HERE/'base.json').read_bytes()).items():
        if sha(folder/k)!=v:raise ValueError('Unexpected application file '+k)
    original=(folder/'settings.bin').read_bytes()
    data=original
    def string(s):
        b=s.encode('ascii')
        if len(b)>126:raise ValueError(s)
        return bytes([len(b)])+b
    marker=string(r'#\Solver\ccx_dynamic.exe')
    if data.count(marker)!=1:raise ValueError('Use default settings on a clean 3.0.0 copy')
    k=data.index(marker)-9
    if data[k-7:k]!=b'#\\Temp\x00' or data[k:k+4]!=struct.pack('<i',1):raise ValueError('Unexpected default profile')
    data=data[:k]+struct.pack('<i',16)+data[k+4:]
    data=data.replace(marker,string('#\\'+EXE[mode].replace('/','\\')))
    pf=folder/('ccx224-'+mode+'.bin')
    pf.write_bytes(data)
    return pf,original
def test(folder,mode,out):
    if out.exists() or not (folder/EXE[mode]).is_file():raise ValueError('Need a fresh test folder and built '+mode)
    pf,initial=profile(folder,mode)
    out.mkdir(parents=True)
    env={k:v for k,v in os.environ.items() if not k.upper().startswith(('CCX_','PASTIX_','MKL_','OPENBLAS_','OMP_','CUDA_VISIBLE_DEVICES'))}
    env.update(MKL_NUM_THREADS='16',OMP_NUM_THREADS='16',OPENBLAS_NUM_THREADS='1')
    if mode!='v100': env.update(CUDA_VISIBLE_DEVICES='-1',PASTIX_GPU='0')
    if mode=='cpu':env.update(CCX_GPU_MODE='cpu',CCX_CPU_GLOBAL='on',CCX_CPU_ADAPTIVE='auto',CCX_CPU_CONTACT_TRIAL='off',CCX_CPU_BLOCK_FP64='off')
    if mode=='v100':env.update(CCX_GPU_MODE='auto')
    cmd=[folder/'PrePoMax.com','--settings',pf,'--noSettingsSave','-f',folder/'Models/Beam_in_tension.STEP','--script',HERE/'beam_check.py','--scriptArgs','auto default','-u','MM_TON_S_C','-g','No','-x','Yes','-w',out,'--report',out/'run.json','--timeout','150']
    with (out/'check.log').open('wb') as log:
        subprocess.run(cmd,env=env,stdout=log,stderr=subprocess.STDOUT,cwd=folder,timeout=210,check=True)
    data=json.loads((out/'readback.json').read_bytes())
    output=(out/'job_output.txt').read_text(encoding='utf8',errors='replace')
    if (folder/'settings.bin').read_bytes()!=initial:raise ValueError('Settings changed')
    if data['job_status']!='OK' or data['job_cpus']!=16 or Path(data['solver']).resolve()!=(folder/EXE[mode]).resolve():raise ValueError('Job configuration')
    if data['nodes']!=data['result_nodes'] or data['elements']!=data['result_elements']:raise ValueError('Incomplete result')
    for term in ['CalculiX Version 2.24','Job finished']+{'stock':['pardiso solver'],'cpu':['CPU_PARDISO VERIFIED'],'v100':['backend=GPU','selected=Tesla V100','solve_verified']}[mode]:
        if term not in output:raise ValueError('Missing solver evidence '+term)
    if 'CalculiX Version 2.22' in output:raise ValueError('Unexpected solver')
    data['solver']=EXE[mode]
    data['settings_unchanged']=True
    (out/'validated.json').write_text(json.dumps(data,indent=2)+'\n')
    print(mode,data['job_status'],data['min_U1_mm'],data['max_Mises_MPa'])
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--app',type=Path,required=True,help='Separate test copy only')
    p.add_argument('--out',type=Path,required=True)
    p.add_argument('--modes',nargs='+',choices=list(EXE),default=list(EXE))
    a=p.parse_args()
    for m in a.modes:test(a.app.resolve(),m,a.out.resolve()/m)

