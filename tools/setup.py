# SPDX-License-Identifier: GPL-2.0-only
"""Build and test the CalculiX 2.24 CPU patch on Windows x64."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import struct
import subprocess
import sys
import tarfile
import tempfile
import urllib.error
import urllib.request
import zipfile


ROOT = Path(__file__).resolve().parent.parent
PATCH = ROOT / 'patches/ccx-2.24-auto.patch'
ARCHIVE = 'https://www.dhondt.de/ccx_2.24.src.tar.bz2'
HEADER_URL = ('https://files.pythonhosted.org/packages/f5/97/6ab9983c7e468d0a4f58189c8d63719a25c08c9579cde170095f00d05480/'
              'mkl_include-2022.2.1-py2.py3-none-win_amd64.whl')
HEADER_SHA = '460874c6e4b7ce5e569fe0ec846ec4de282fc1a9556215201d57ee10c7cfbdd6'
MANIFEST = json.loads((ROOT / 'patches/manifest.json').read_bytes())


def require(condition, message):
    if not condition:
        raise ValueError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


def fetch(urls, expected, cache, offline=False):
    name = urls[0].rsplit('/', 1)[-1]
    require(re.fullmatch(r'[-+.a-zA-Z0-9_]+', name), 'Invalid package filename')
    path = cache / name
    if path.is_file():
        require(digest(path) == expected, 'SHA-256 mismatch in cache: ' + str(path))
        return path
    require(not offline, 'Missing cached package: ' + name)
    error = None
    for url in urls:
        print('Downloading ' + name, flush=True)
        temp = None
        try:
            request = urllib.request.Request(url, headers={'User-Agent': 'CCX224-Auto-Build/1'})
            with tempfile.NamedTemporaryFile(dir=cache, prefix=name+'.', suffix='.part', delete=False) as f:
                temp = Path(f.name)
                with urllib.request.urlopen(request, timeout=75) as reader:
                    require(reader.url.startswith('https://'), 'Download did not use HTTPS')
                    while block := reader.read(1024*1024):
                        require(f.tell()+len(block) <= 256*1024**2, 'Unexpected download size')
                        f.write(block)
            require(digest(temp) == expected, 'SHA-256 mismatch: '+name)
            temp.replace(path)
            return path
        except (OSError, ValueError) as exc:
            error = exc
        finally:
            if temp and temp.exists():
                temp.unlink()
    raise RuntimeError('Could not retrieve verified package: '+name) from error


def windows_path(parent, name):
    posix = PurePosixPath(name)
    require(not posix.is_absolute() and '\\' not in name and ':' not in name and '..' not in posix.parts,
            'Unexpected archive path: '+name)
    resolved = parent.joinpath(*posix.parts).resolve()
    require(resolved.is_relative_to(parent.resolve()), 'Archive path outside its destination')
    return resolved


def unpack_source(archive, target):
    target.mkdir()
    prefix = PurePosixPath('CalculiX/ccx_2.24/src')
    with tarfile.open(archive, 'r:bz2') as f:
        for member in f:
            name = PurePosixPath(member.name)
            if member.isfile() and name.parent == prefix:
                path = windows_path(target, name.name)
                with f.extractfile(member) as reader, path.open('xb') as writer:
                    shutil.copyfileobj(reader, writer)
    require((target/'Makefile.inc').is_file(), 'Expected official CalculiX sources')


def unpack_toolchain(cache, out, offline):
    rows = [line.split() for line in (ROOT/'tools/msys2-packages.sha256').read_text().splitlines()]
    require(len(rows) == 26, 'Incomplete package manifest')
    out.mkdir()
    toolchain = out/'ucrt64'
    toolchain.mkdir()

    def download(row):
        value, name = row
        require(re.fullmatch(r'mingw-w64-ucrt-x86_64-[-+.a-zA-Z0-9_]+\.pkg\.tar\.zst', name), 'Invalid toolchain file')
        return fetch(('https://repo.msys2.org/mingw/ucrt64/'+name,
                      'https://mirror.msys2.org/mingw/ucrt64/'+name), value, cache, offline)

    with ThreadPoolExecutor(max_workers=4) as pool:
        for package in pool.map(download, rows):
            with tarfile.open(package, 'r|zst') as contents:
                for entry in contents:
                    parts = PurePosixPath(entry.name).parts
                    if not (entry.isfile() or entry.islnk()) or parts[:1] != ('ucrt64',):
                        continue
                    path = windows_path(out, entry.name)
                    path.parent.mkdir(parents=True, exist_ok=True)
                    if entry.islnk():
                        source = windows_path(out, entry.linkname)
                        require(source.is_file() and source.is_relative_to(toolchain), 'Invalid toolchain hard link')
                        if source != path:
                            shutil.copyfile(source, path)
                    else:
                        with contents.extractfile(entry) as reader, path.open('wb') as writer:
                            shutil.copyfileobj(reader, writer)
    require((toolchain/'bin/gfortran.exe').is_file(), 'Toolchain is incomplete')
    return toolchain


def unpack_headers(wheel, target):
    target.mkdir()
    with zipfile.ZipFile(wheel) as contents:
        for name in contents.namelist():
            path = PurePosixPath(name)
            if path.parent.name == 'include' and path.suffix == '.h':
                windows_path(target, path.name).write_bytes(contents.read(name))
    require((target/'mkl_service.h').is_file(), 'Intel header package is incomplete')


def office_runtime(selected):
    names = json.loads((ROOT/'tools/mkl-runtime.json').read_bytes())
    for candidate in (selected/'Solver', selected):
        if all((candidate/name).is_file() for name in names):
            for name, checksum in names.items():
                require(digest(candidate/name) == checksum, 'Expected PrePoMax 3.0.0 runtime DLL: '+name)
            return candidate.resolve()
    raise ValueError('Select a clean PrePoMax 3.0.0 folder or its Solver folder')


def select_runtime():
    shell = Path(os.environ['SystemRoot'])/'System32/WindowsPowerShell/v1.0/powershell.exe'
    code = ("Add-Type -AssemblyName System.Windows.Forms;"
            "$d=New-Object System.Windows.Forms.FolderBrowserDialog;"
            "$d.Description='Select the PrePoMax 3.0.0 folder (or its Solver folder)';"
            "$d.ShowNewFolderButton=$false;"
            "if($d.ShowDialog() -eq 'OK'){[Console]::OutputEncoding=[Text.Encoding]::UTF8;"
            "[Console]::WriteLine($d.SelectedPath)}")
    response = subprocess.run([shell,'-NoProfile','-STA','-Command',code],
                              capture_output=True, encoding='utf-8', check=True)
    selected = response.stdout.strip()
    require(selected, 'No PrePoMax folder selected')
    return Path(selected)


def apply_patch(upstream, modified):
    patch_bytes = PATCH.read_bytes().replace(b'\r\n', b'\n')
    require(sha(patch_bytes) == MANIFEST['patch_sha256'], 'Patch SHA-256 mismatch')
    lines = iter(patch_bytes.decode('ascii').splitlines(keepends=True))
    line = next(lines, None)
    files = {}
    while line is not None:
        before = line
        after = next(lines, '')
        match = re.fullmatch(r'\+\+\+ b/([a-zA-Z0-9_.-]+\.(?:c|cpp|h|hpp|f))\n', after)
        require(match and before.startswith('--- '), 'Invalid patch file entry')
        name = match[1]
        require(name not in files and name in MANIFEST['files'], 'Unexpected patch target')
        expected = MANIFEST['files'][name]
        original = upstream/name
        if before == '--- /dev/null\n':
            require(not expected['original'] and not original.exists(), 'Expected a new module')
            data = b''
        else:
            require(before == '--- a/'+name+'\n', 'Invalid original patch path')
            data = original.read_bytes().replace(b'\r\n', b'\n')
            require(sha(data) == expected['original'], 'Unexpected upstream file: '+name)
        old = data.decode('ascii').splitlines(keepends=True)
        output = []
        used = 0
        line = next(lines, None)
        while line and line.startswith('@@ '):
            h = re.match(r'^@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@', line)
            require(h, 'Malformed patch hunk in '+name)
            old_count, new_count = (int(h[i]) if h[i] is not None else 1 for i in (2,4))
            start = int(h[1]) - (old_count != 0)
            require(used <= start <= len(old), 'Invalid patch range')
            output.extend(old[used:start])
            used = start
            new_start = int(h[3]) - (new_count != 0)
            require(new_start == len(output), 'Unexpected output offset')
            read = written = 0
            while read < old_count or written < new_count:
                part = next(lines, None)
                require(part and part[0] in ' -+', 'Missing patch content')
                if part[0] in ' -':
                    require(read < old_count and used < len(old) and old[used] == part[1:],
                            'Patch context differs: '+name)
                    read += 1
                    used += 1
                if part[0] in ' +':
                    require(written < new_count, 'Unexpected patch addition')
                    written += 1
                    output.append(part[1:])
            line = next(lines, None)
        output.extend(old[used:])
        body = ''.join(output).encode('ascii')
        require(sha(body) == expected['modified'], 'Patched file hash differs: '+name)
        files[name] = body
    require(files.keys() == MANIFEST['files'].keys(), 'Missing patched files')
    modified.mkdir()
    for name, body in files.items():
        (modified/name).write_bytes(body)
    return list(files)


def clean_environment():
    clear = ('CCX_', 'OMP_', 'MKL_', 'OPENBLAS_', 'KMP_', 'PASTIX_',
             'GCC_EXEC_PREFIX','CPATH','LIBRARY_PATH','C_INCLUDE_PATH','GFORTRAN_INCLUDE')
    return {k:v for k,v in os.environ.items() if not k.upper().startswith(clear)}


def build_solver(out, source, changed, toolchain, headers, runtime, jobs):
    reference = out/'reference'
    build_log = out/'build.log'
    with build_log.open('xb') as log:
        done = subprocess.run([sys.executable,'-I','-B','-u','-X','utf8',ROOT/'tools/build_reference.py',
                               '--src',source,'--toolchain',toolchain,'--mkl-include',headers,
                               '--mkl-runtime',runtime,'--out',reference,'--jobs',str(jobs)],
                              stdout=log, stderr=subprocess.STDOUT, env=clean_environment(), timeout=600)
    require(done.returncode == 0, 'Reference build failed. See '+str(build_log))
    names = apply_patch(source, changed)
    flags = json.loads((reference/'reference.json').read_bytes())
    units = MANIFEST['order']
    require(len(set(units)) == len(units) and set(units) == {n for n in names if n.endswith(('.c','.cpp','.f'))},
            'Unexpected compilation order or unit set')
    env = clean_environment()
    env['PATH'] = str(toolchain/'bin')+os.pathsep+env['PATH']
    env['TEMP'] = env['TMP'] = str(out)

    def run(args):
        with build_log.open('ab') as log:
            result = subprocess.run(args, cwd=out, env=env, stdout=log, stderr=subprocess.STDOUT, timeout=180)
        require(result.returncode == 0, 'Patch build failed. See '+str(build_log))

    objects = []
    for name in units:
        obj = changed/(name+'.o')
        if name.endswith('.f'):
            opts = ['gfortran.exe', *flags['fflags'], '-I'+str(source)]
        elif name.endswith('.cpp'):
            opts = ['g++.exe','-O2','-fopenmp','-std=gnu++17','-ffp-contract=off',
                    '-D__USE_MINGW_ANSI_STDIO=0','-Wall','-Wextra']
        else:
            opts = ['gcc.exe', *flags['cflags']]
            if name != 'precontact.c':
                opts.append('-DCCX_SERIAL_VECTOR_BYTES=1048576')
        run([toolchain/'bin'/opts[0], *opts[1:], '-ffile-prefix-map='+str(changed)+'=patched',
             '-c',changed/name,'-o',obj])
        objects.append(obj)
    solver = out/'solver'
    shutil.copytree(reference/'bin',solver)
    run([toolchain/'bin/gfortran.exe','-fopenmp','-Wl,-s,--no-insert-timestamp,--wrap=pardiso_',
         '-o',solver/'ccx_2.24_auto.exe',*objects,reference/'ccx.a',reference/'libccxmkl.a',
         '-Wl,--wrap=near3d_','-Wl,-Bstatic','-lstdc++','-Wl,-Bdynamic',
         '-L'+str(toolchain/'lib'),'-lspoolesMT','-lspooles','-larpack','-lopenblas','-lwinpthread','-lgomp','-lquadmath','-lm'])
    run([toolchain/'bin/gcc.exe','-std=c11','-O2','-Wall','-Wextra','-Werror','-municode',
         '-static','-s','-Wl,--no-insert-timestamp','-o',solver/'ccx-auto-launch.exe',
         ROOT/'launcher/ccx-auto-launch.c'])
    return solver


def numbers_after(text, phrase, count):
    rows = []
    active = False
    for line in text.splitlines():
        if line.lstrip().startswith(phrase):
            active = True
        elif active and line.strip():
            tokens = line.split()
            if re.fullmatch(r'\d+',tokens[0]) and len(tokens)==count:
                rows.append([float(v) for v in tokens])
            elif rows:
                break
    require(rows, 'Missing numerical output: '+phrase)
    return rows


def smoke(solver, out):
    results = {}
    for mode, executable in (('stock','ccx_2.24.exe'),('auto','ccx-auto-launch.exe')):
        run = out/'demo'/mode
        run.mkdir(parents=True)
        shutil.copyfile(ROOT/'examples/Beam_Check.inp',run/'Beam_Check.inp')
        env = clean_environment()
        env.update(OMP_NUM_THREADS='16',MKL_NUM_THREADS='16',CCX_AUTO_TRACE='1')
        log = run/'solver.log'
        with log.open('xb') as f:
            result = subprocess.run([solver/executable,'-i','Beam_Check'],cwd=run,env=env,
                                    stdout=f,stderr=subprocess.STDOUT,timeout=90)
        log_text = log.read_text(encoding='utf8',errors='replace')
        require(result.returncode==0 and 'CalculiX Version 2.24' in log_text and 'Job finished' in log_text
                and re.search(r'\*ERROR',log_text,re.I) is None, mode+' example failed: '+str(log))
        if mode=='auto':
            require('CCX_AUTO restored_omp threads=16' in log_text and 'CCX_AUTO tiny_factor' in log_text,
                    'Expected small-model path was not exercised')
        text = (run/'Beam_Check.dat').read_text(encoding='ascii')
        displacements = numbers_after(text,'displacements',4)
        stresses = numbers_after(text,'stresses',8)
        require(len(displacements)==4 and len(stresses)==8, 'Unexpected example result size')
        require(max(abs(row[1]-0.04) for row in displacements)<1e-7, 'Axial displacement differs from 0.040 mm')
        require(max(abs(row[2]-42) for row in stresses)<1e-5, 'Axial stress differs from 42 MPa')
        require(all(abs(value)<1e-7 for row in displacements for value in row[2:]), 'Unexpected transverse displacement')
        require(all(abs(value)<1e-5 for row in stresses for value in row[3:]), 'Unexpected secondary stress')
        results[mode] = {'tip_u_mm':[row[1] for row in displacements],
                         'axial_stress_mpa':[row[2] for row in stresses]}
    require(results['stock']==results['auto'], 'Printed example values differ')
    (out/'demo/verified.json').write_text(json.dumps(results,indent=2)+'\n',encoding='ascii')
    return results


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--prepomax',type=Path,help='PrePoMax 3.0.0 or its Solver folder; a picker is used by default')
    p.add_argument('--out',type=Path,help='New destination, outside the downloaded source kit')
    p.add_argument('--cache',type=Path,default=Path(os.environ.get('CCX224_CACHE',Path(os.environ['LOCALAPPDATA'])/'CCX224-Auto'/'cache')))
    p.add_argument('--offline',action='store_true',help='Use only hash-checked, previously downloaded packages')
    p.add_argument('--jobs',type=int,default=min(os.cpu_count() or 4,8))
    args = p.parse_args()
    require(sys.platform=='win32' and struct.calcsize('P')==8 and sys.version_info>=(3,14), 'Use the Windows x64 quick-start script')
    require(1<=args.jobs<=32, 'Use 1 to 32 build jobs')
    runtime = office_runtime((args.prepomax or select_runtime()).resolve(strict=True))
    cache = args.cache.resolve()
    cache.mkdir(parents=True,exist_ok=True)
    if args.out is None:
        builds = Path(os.environ['LOCALAPPDATA'])/'CCX224-Auto'/'builds'
        builds.mkdir(parents=True,exist_ok=True)
        out = Path(tempfile.mkdtemp(prefix='CCX224-',dir=builds)).resolve()
    else:
        out = args.out.resolve()
        require(not out.is_relative_to(ROOT), 'Choose a new output directory outside the kit')
        out.mkdir(parents=True,exist_ok=False)
    print('Output:',out,flush=True)
    print('1/4  Check source archive and prepare the toolchain',flush=True)
    archive = fetch((ARCHIVE,),MANIFEST['archive_sha256'],cache,args.offline)
    source = out/'upstream'
    unpack_source(archive,source)
    toolchain = unpack_toolchain(cache,out/'toolchain',args.offline)
    headers = out/'headers'
    unpack_headers(fetch((HEADER_URL,),HEADER_SHA,cache,args.offline),headers)
    print('2/4  Build stock and patched CalculiX 2.24',flush=True)
    solver = build_solver(out,source,out/'patched',toolchain,headers,runtime,args.jobs)
    print('3/4  Run the original and patched solver on the beam check',flush=True)
    smoke(solver,out)
    print('4/4  Ready: 0.040 mm axial displacement and 42 MPa axial stress',flush=True)
    print('CalculiX executable for PrePoMax:',solver/'ccx-auto-launch.exe',flush=True)
    print('Results:',out/'demo/verified.json',flush=True)
    print('Keep the local build in its private folder.',flush=True)


if __name__=='__main__':
    try:
        main()
    except (OSError, ValueError, RuntimeError, subprocess.SubprocessError) as exc:
        sys.exit('Setup stopped: '+str(exc))

