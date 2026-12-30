"""Build the NVIDIA F solver next to a completed CPU trial6 installation.
SPDX-License-Identifier: GPL-2.0-only
"""
import argparse
import json
import re
import hashlib
import os
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, str(ROOT))  # Also support embedded Python in isolated mode.
from restore import restore

LAUNCHERS = ('CCX_Auto.exe', 'CCX_GPU.exe')
MODULES = ('ccxgpu.dll', 'ccxgpu_inherited.dll', 'ccxgpu_fp64_iterative.dll',
           'ccxcontact.dll', 'ccxelements.dll', 'ccxgpu_fp64.dll', 'ccxgpu_gmres.dll')
UCRT = ('libarpack.dll', 'libgcc_s_seh-1.dll', 'libgfortran-5.dll', 'libgomp-1.dll',
        'libopenblas.dll', 'libquadmath-0.dll', 'libwinpthread-1.dll')
CUDSS = ('cudss64_1.dll', 'cudss_mtlayer_vcomp14064_1.dll')


def sha(path):
    with path.open('rb') as src:
        return hashlib.file_digest(src, 'sha256').hexdigest()


def check_dependencies(tc, sdk, cuda_bin):
    paths = {name: tc / 'bin' / name for name in UCRT}
    paths.update({name: cuda_bin / name for name in CUDSS})
    for name in ('include/cudss.h', 'include/cudss_data_types.h',
                 'include/cudss_distributed_interface.h',
                 'include/cudss_threading_interface.h', 'lib/cudss.lib'):
        paths[name] = sdk / name
    records = {}
    for line in (ROOT / 'external.sha256').read_text(encoding='ascii').splitlines():
        digest, name = line.split('  ')
        records[name] = digest
    if paths.keys() != records.keys():
        raise SystemExit('Invalid dependency checklist')
    for name, path in paths.items():
        if not path.is_file():
            raise SystemExit(f'Missing dependency {path}')
        if sha(path) != records[name]:
            if name not in UCRT:
                raise SystemExit(f'Expected cuDSS 1.0.0.35 for CUDA 12. File mismatch at {path}')
            raise SystemExit(f'Expected the CPU kit UCRT64 runtime for {name}.')
    return paths


def stage(out, dependencies):
    dest = out / 'SolverGPU'
    core = out / 'corebuild/ccx_gpu_core.exe'
    inputs = {name: out / 'modules' / name for name in LAUNCHERS + MODULES}
    inputs[core.name] = core
    inputs.update({name: dependencies[name] for name in UCRT + CUDSS})
    for name, path in inputs.items():
        with path.open('rb') as f:
            if f.read(2) != b'MZ':
                raise SystemExit(f'Invalid executable {name}')
    dest.mkdir(parents=True, exist_ok=False)
    (dest / 'runtime').mkdir()
    sums = []
    for name, path in inputs.items():
        target = dest / name if name in LAUNCHERS else dest / 'runtime' / name
        shutil.copyfile(path, target)
        digest = sha(target)
        if digest != sha(path):
            raise SystemExit(f'Copy verification failed for {name}')
        sums.append(f'{digest}  {target.relative_to(dest.parent).as_posix()}')
    (out / 'payload.sha256').write_text('\n'.join(sorted(sums)) + '\n', encoding='ascii')
    dest = dest.rename(out.parent / 'SolverGPU')
    print(f'Local build complete. Verified {len(sums)} staged files under {dest}.')
    print('Keep the generated payload private. See LICENSES.md for distribution review.')


def cuda_build_environment(sdk, out):
    # A CPU developer shell can have a newer MSVC version loaded.
    # Start the CUDA child with only basic OS settings and the requested
    # toolkit. rebuild_modules.cmd then initializes its own VS 2022 tools.
    keep = {'ALLUSERSPROFILE', 'APPDATA', 'COMSPEC', 'COMMONPROGRAMFILES',
            'COMMONPROGRAMFILES(X86)', 'COMMONPROGRAMW6432', 'CUDA_PATH_V12_9',
            'HOMEDRIVE', 'HOMEPATH', 'LOCALAPPDATA', 'NUMBER_OF_PROCESSORS',
            'OS', 'PATHEXT', 'PROCESSOR_ARCHITECTURE', 'PROCESSOR_IDENTIFIER',
            'PROGRAMDATA', 'PROGRAMFILES', 'PROGRAMFILES(X86)', 'PROGRAMW6432',
            'PUBLIC', 'SYSTEMDRIVE', 'SYSTEMROOT', 'TEMP', 'TMP', 'USERPROFILE',
            'USERNAME', 'USERDOMAIN', 'VC_ENV', 'WINDIR'}
    child = {k: v for k, v in os.environ.items() if k.upper() in keep}
    win = Path(os.environ['SystemRoot'])
    cuda = Path(os.environ['CUDA_PATH_V12_9'])
    child['PATH'] = os.pathsep.join(map(str, (win / 'System32', win,
        win / 'System32/Wbem', win / 'System32/WindowsPowerShell/v1.0', cuda / 'bin')))
    child.update(CUDA_PATH=str(cuda), CUDSS_ROOT=str(sdk), GPU_OUT=str(out / 'modules'))
    child['TEMP'] = child['TMP'] = str(out)
    # Use the same capability set for CUDA code generation and host checks.
    text = (ROOT / 'cuda_targets.h').read_text(encoding='ascii')
    values = re.search(r'targets\[\] = \{([0-9, ]+)\}', text)
    if not values:
        raise SystemExit('Cannot read CUDA target list')
    targets = [int(x) for x in values[1].split(',')]
    child['GPU_TARGETS'] = '--threads 2 ' + ' '.join(
        f'-gencode=arch=compute_{cc},code=sm_{cc}' for cc in targets)
    print('CUDA targets:', *targets, flush=True)
    return child


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True, help='Existing CPU trial6 build directory')
    parser.add_argument('--cudss', type=Path, required=True, help='cuDSS 1.0.0.35 CUDA 12 root with include, lib and bin')
    parser.add_argument('--cudss-bin', type=Path, help='alternate folder with cuDSS runtime DLLs')
    parser.add_argument('--jobs', type=int, choices=range(1, 17), default=4)
    args = parser.parse_args()
    if os.name != 'nt' or sys.version_info < (3, 11) or sys.maxsize < 2**32:
        raise SystemExit('Use 64-bit Windows and Python 3.11 or later.')
    parent, sdk = args.out.resolve(strict=True), args.cudss.resolve(strict=True)
    if parent.is_relative_to(ROOT.parent) or (parent/'SolverGPU').exists():
        raise SystemExit('Use a completed CPU build outside this kit, without an existing SolverGPU.')
    tc = parent / 'toolchain/ucrt64'
    for name in ('ccx-auto-launch.exe', 'ccx_2.24_auto.exe'):
        if not (parent/'solver'/name).is_file():
            raise SystemExit('Run CPU trial6 setup first. Missing '+name)
    for name, checksum in json.loads((ROOT/'mkl-runtime.json').read_bytes()).items():
        if sha(parent/'solver'/name) != checksum:
            raise SystemExit('Unexpected MKL runtime in the CPU build: '+name)
    cuda = os.environ.get('CUDA_PATH_V12_9')
    if not cuda or not Path(cuda).is_absolute() or not (Path(cuda) / 'bin/nvcc.exe').is_file():
        raise SystemExit('Set CUDA_PATH_V12_9 to the CUDA 12.9 Toolkit folder.')
    vc = Path(os.environ.get('VC_ENV', Path(os.environ['ProgramFiles(x86)']) /
              'Microsoft Visual Studio/2022/BuildTools/VC/Auxiliary/Build/vcvars64.bat'))
    if not vc.is_absolute() or not vc.is_file():
        raise SystemExit('Set VC_ENV to the absolute path of VS 2022 vcvars64.bat.')
    dependencies = check_dependencies(tc, sdk, (args.cudss_bin or sdk/'bin').resolve())
    out = parent / 'gpu-build'
    if out.exists():
        import tempfile
        out = Path(tempfile.mkdtemp(prefix='gpu-build-', dir=parent))
    else:
        out.mkdir()
    print('GPU workspace:', out, flush=True)
    env = cuda_build_environment(sdk, out)
    restore(parent/'upstream', out/'core')
    subprocess.run([sys.executable, '-B', str(out/'core/build.py'), '--toolchain', str(tc),
                    '--out', str(out/'corebuild'), '--jobs', str(args.jobs)], check=True)
    command = r'cmd.exe /d /v:off /c rebuild_modules.cmd "%GPU_OUT%"'
    subprocess.run(command, executable=str(Path(os.environ['SystemRoot']) / 'System32/cmd.exe'),
                   cwd=ROOT, check=True, env=env)
    stage(out, dependencies)


if __name__ == '__main__':
    main()
