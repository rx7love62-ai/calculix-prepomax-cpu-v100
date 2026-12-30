"""Verify staged bytes and embedded CUDA targets without running a model.
SPDX-License-Identifier: GPL-2.0-only
"""
from pathlib import Path
import argparse
import hashlib
import os
import re
import subprocess

HERE = Path(__file__).resolve().parent
KERNELS = ('ccxgpu_fp64_iterative', 'ccxgpu_fp64', 'ccxgpu_inherited',
           'ccxgpu_gmres', 'ccxelements', 'ccxcontact')


def verify(out):
    target = out/'SolverGPU'
    manifests = list(out.glob('gpu-build*/payload.sha256'))
    if len(manifests) != 1:
        raise ValueError('Expected one GPU payload.sha256 under the build root')
    sums = {}
    for row in manifests[0].read_text(encoding='ascii').splitlines():
        digest, name = row.split('  ')
        if not re.fullmatch('[0-9a-f]{64}', digest) or name in sums:
            raise ValueError('Malformed or duplicate SHA-256 record')
        sums[name] = digest
    files = {f.relative_to(out).as_posix(): f for f in target.rglob('*')
             if f.is_file() and f.suffix.lower() in {'.dll', '.exe'}}
    if len(files) != 19 or set(files) != set(sums):
        raise ValueError('Expected exactly the 19 staged executables and libraries')
    for name, path in files.items():
        with path.open('rb') as f:
            if hashlib.file_digest(f, 'sha256').hexdigest() != sums[name]:
                raise ValueError('Invalid digest for '+name)
    print('Readback OK for 19 executable and library files.')
    text = (HERE/'cuda_targets.h').read_text(encoding='ascii')
    values = re.search(r'targets\[\] = \{([0-9, ]+)\}', text)
    if not values:
        raise ValueError('Invalid CUDA target list')
    wanted = {int(value) for value in values[1].split(',')}
    if 'CUDA_PATH_V12_9' not in os.environ:
        raise ValueError('Set CUDA_PATH_V12_9 to the CUDA 12.9 Toolkit folder')
    tool = Path(os.environ['CUDA_PATH_V12_9'])/'bin/cuobjdump.exe'
    for name in KERNELS:
        path = target/'runtime'/(name+'.dll')
        data = subprocess.check_output([str(tool), '--list-elf', str(path)])
        actual = {int(i) for i in re.findall(rb'\.sm_(\d+)\.cubin', data)}
        if actual != wanted:
            raise ValueError(f'Unexpected CUDA targets for {path.name}: {sorted(actual)}')
        print(path.name, *sorted(actual))
    print('Kernel targets verified. No device or numerical tests were run.')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True, help='Completed combined build root')
    verify(parser.parse_args().out.resolve(strict=True))
