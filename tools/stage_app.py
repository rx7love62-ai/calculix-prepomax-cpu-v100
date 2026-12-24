"""Make a separate PrePoMax 3.0.0 test copy. Keep every existing installation intact."""
# SPDX-License-Identifier: GPL-2.0-only
import argparse, hashlib, json, shutil, os
from pathlib import Path
HERE=Path(__file__).resolve().parent
def sha(p):
    with p.open('rb') as f:return hashlib.file_digest(f,'sha256').hexdigest()
def check(ok,why):
    if not ok:raise ValueError(why)
def main():
    p=argparse.ArgumentParser(description=__doc__)
    for k in ['app','stock','cpu','v100','out']:p.add_argument('--'+k,type=Path,required=True)
    p.add_argument('--pressure',action='store_true',help='Compatibility flag. Pressure support is already included.')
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
    if a.pressure: print('Pressure support is already included in the CPU preview.')
    for k in ['SolverStock/ccx_2.24.exe','SolverCPU/CCX_CPU.exe','SolverV100/CCX_Auto.exe']:
        print(k,sha(dest/k))
if __name__=='__main__':main()

