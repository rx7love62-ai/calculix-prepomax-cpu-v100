"""Make a separate PrePoMax 3.0.0 test copy. Keep every existing installation intact."""
# SPDX-License-Identifier: GPL-2.0-only
import argparse, hashlib, json, shutil, os, sys, tempfile
from pathlib import Path
HERE=Path(__file__).resolve().parent
def sha(p):
    with p.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def check(ok,why):
    if not ok:raise ValueError(why)
def pressure(folder):
    # The optional launcher understands explicitly loaded element faces in PrePoMax.
    # Build in a private temp directory. Keep the original timing launcher untouched.
    root=HERE.parent
    sys.path.insert(0,str(root))
    import restore_sources
    with tempfile.TemporaryDirectory(dir=folder.parent) as tmp:
        work=Path(tmp)
        cpu=work/'cpu'
        launch=cpu/'launcher'
        shutil.copytree(root/'source/cpu/launcher',launch)
        shutil.copyfile(root/'source/cpu/build_cpu.py',cpu/'build_cpu.py')
        names=['native_input.h','native_route.h']
        raw=(root/'changes/element-pressure.patch').read_bytes()
        patch=work/'pressure.patch'
        patch.write_bytes(b''.join(line for line in raw.replace(b'\r\n',b'\n').splitlines(True) if not line.startswith(b'diff --git ')).replace(b'a/launcher/',b'a/src/').replace(b'b/launcher/',b'b/src/'))
        data=restore_sources.apply_diff({name:(launch/name).read_bytes() for name in names},patch)
        check(set(data)==set(names),'unexpected launcher change')
        for name,body in data.items():
            if b'\r\n' in (launch/name).read_bytes():body=body.replace(b'\n',b'\r\n')
            (launch/name).write_bytes(body)
        sys.path.insert(0,str(cpu))
        import build_cpu
        check(build_cpu.HERE==cpu,'wrong builder')
        build_cpu.launcher(work,folder)
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ['app','stock','cpu','v100','out']:p.add_argument('--'+k,type=Path,required=True)
    p.add_argument('--pressure',action='store_true',help='Build optional UI launcher in this copy (x64 MSVC prompt)')
    a=p.parse_args()
    dest=a.out.resolve()
    parts={'':a.app.resolve(),'SolverStock':a.stock.resolve(),'SolverCPU':a.cpu.resolve(),'SolverV100':a.v100.resolve()}
    check(not dest.exists() and all(src.is_dir() and not dest.is_relative_to(src) for src in parts.values()),'choose a new folder outside sources')
    for k,h in json.loads((HERE/'base.json').read_bytes()).items():check(sha(a.app/k)==h,'unexpected application file '+k)
    for name,src in parts.items():
        shutil.copytree(src,dest/name)
        if name:
            for f in src.rglob('*'):
                if f.is_file(): check(sha(f)==sha(dest/name/f.relative_to(src)),'copy failure')
    if a.pressure: pressure(dest/'SolverCPU')
    for k in ['SolverStock/ccx_2.24.exe','SolverCPU/CCX_CPU.exe','SolverV100/CCX_Auto.exe']:
        print(k,sha(dest/k))
if __name__=='__main__':main()

