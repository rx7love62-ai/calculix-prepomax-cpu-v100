"""Compile the unmodified upstream CalculiX 2.24 sources on Windows x64 with MKL LP64."""
# SPDX-License-Identifier: GPL-2.0-only
import argparse, concurrent.futures as cf, hashlib,json,os,re,shutil,subprocess,sys,time
from pathlib import Path
def digest(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def run(cmd,cwd,log):
    with log.open('wb') as f:
        rc=subprocess.run(cmd,cwd=cwd,stdin=subprocess.DEVNULL,stdout=f,stderr=subprocess.STDOUT).returncode
    if rc:raise RuntimeError(str(log)+'\n'+log.read_text(encoding='utf8',errors='replace')[-1800:])
def build():
    a=argparse.ArgumentParser(description=__doc__)
    for key in ('src','toolchain','mkl-include','mkl-runtime','out'):a.add_argument('--'+key,required=True,type=Path)
    a.add_argument('--jobs',type=int,default=6)
    p=a.parse_args()
    src,tc,h,runtime,out=[i.resolve() for i in (p.src,p.toolchain,p.mkl_include,p.mkl_runtime,p.out)]
    if src in out.parents or out==src or not 1<=p.jobs<=32:raise ValueError('Invalid output or jobs')
    logs=out/'logs'
    dest=out/'bin'
    for d in [logs,dest]: d.mkdir(parents=True,exist_ok=True)
    os.environ['PATH']=str(tc/'bin')+os.pathsep+os.environ['PATH']
    os.environ['TEMP']=os.environ['TMP']=str(out)
    os.environ['LANG']='C'
    for key in ['GCC_EXEC_PREFIX','CPATH','LIBRARY_PATH','C_INCLUDE_PATH','GFORTRAN_INCLUDE']:os.environ.pop(key,None)
    def tool(name):return str(tc/'bin'/(name+'.exe'))
    base=['-O2','-fopenmp','-ffp-contract=off','-ffile-prefix-map='+str(src)+'=src','-ffile-prefix-map='+str(tc)+'=ucrt64']
    cflags=base+['-std=gnu11','-fcommon','-I'+str(src),'-I'+str(tc/'include/spooles'),'-I'+str(h),'-DARCH=Linux','-D__WIN32','-DPARDISO','-DSPOOLES','-DUSE_MT=1','-DARPACK','-DMATRIXSTORAGE','-DNETWORKOUT','-Wno-incompatible-pointer-types','-Wno-implicit-function-declaration','-Wno-return-mismatch']
    fflags=base+['-cpp','-fallow-argument-mismatch']
    listing=(src/'Makefile.inc').read_text().replace('\\\n',' ')
    units=[n for row in re.findall(r'^SCCX[FC]\s*=([^\n]*)',listing,re.M) for n in row.split()]+['buildinfo.c','ccx_2.24.c']
    if len(set(units))!=len(units) or len(units)<1100 or 'pardiso.c' not in units:raise ValueError('Source list error')
    if any(not (src/u).is_file() for u in units):raise ValueError([u for u in units if not (src/u).is_file()])
    print('Units',len(units),flush=True)
    def compile_unit(u):
        cc,flags=('gfortran',fflags) if u.endswith(('.f','.f90')) else ('gcc',cflags)
        obj=out/(u+'.o')
        rec=out/(u+'.key')
        cmd=[tool(cc),*flags,'-c',u,'-o',str(obj)]
        key=digest(src/u)+repr(cmd)
        if obj.exists() and rec.is_file() and rec.read_text()==key+digest(obj):return
        run(cmd,src,logs/(u+'.log'))
        rec.write_text(key+digest(obj))
    nerr=0
    with cf.ThreadPoolExecutor(p.jobs) as pool:
        pending=[pool.submit(compile_unit,u) for u in reversed(units)]
        for i,task in enumerate(cf.as_completed(pending)):
            if task.exception():
                nerr+=1
                if nerr<=8:print(str(task.exception()),flush=True)
            if not (i+1)%150:print('Completed',i+1,flush=True)
    if nerr:raise RuntimeError(str(nerr)+' compile errors')
    (out/'mkl.def').write_text('LIBRARY "mkl_rt.2.dll"\nEXPORTS\npardiso_\nMKL_Domain_Set_Num_Threads\n')
    run([tool('dlltool'),'-d','mkl.def','-l','libccxmkl.a'],out,logs/'dlltool.log')
    (out/'list.rsp').write_text('\n'.join(n+'.o' for n in units[:-1])+'\n')
    if (out/'ccx.a').exists():(out/'ccx.a').unlink()
    run([tool('ar'),'rcs','ccx.a','@list.rsp'],out,logs/'archive.log')
    exe=dest/'ccx_2.24.exe'
    run([tool('gfortran'),'-fopenmp','-Wl,-s,--no-insert-timestamp','-o',str(exe),'ccx_2.24.c.o','ccx.a','libccxmkl.a','-L'+str(tc/'lib'),'-lspoolesMT','-lspooles','-larpack','-lopenblas','-lwinpthread','-lgomp','-lquadmath','-lm'],out,logs/'link.log')
    for name in 'libarpack.dll libgcc_s_seh-1.dll libgfortran-5.dll libgomp-1.dll libopenblas.dll libquadmath-0.dll libwinpthread-1.dll'.split():shutil.copy2(tc/'bin'/name,dest/name)
    for name in 'mkl_core.2.dll mkl_def.2.dll mkl_intel_thread.2.dll mkl_rt.2.dll libiomp5md.dll'.split():shutil.copy2(runtime/name,dest/name)
    (out/'reference.json').write_text(json.dumps(dict(cflags=cflags,fflags=fflags,units={u:digest(src/u) for u in units},outputs={q.name:digest(q) for q in dest.iterdir()}),indent=2))
    print('Built',exe,digest(exe))
if __name__=='__main__':build()

