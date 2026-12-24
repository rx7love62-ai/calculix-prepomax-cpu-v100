"""Build the LP64 CalculiX CPU variant using native UCRT64 tools."""
from pathlib import Path
from concurrent.futures import ThreadPoolExecutor, as_completed
import argparse
import datetime
import hashlib
import json
import os
import re
import subprocess
import time

ROOT = Path(__file__).resolve().parent


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def run_logged(args, log, cwd, env):
    with log.open('wb') as output:
        process = subprocess.run(args, stdout=output, stderr=subprocess.STDOUT,
                                 cwd=cwd, env=env, stdin=subprocess.DEVNULL)
    if process.returncode:
        tail = log.read_text(encoding='utf-8', errors='replace')[-10000:]
        raise RuntimeError(f'Command failed ({process.returncode}), log {log}:\n{tail}')


def source_lists(src):
    text = (src / 'Makefile.inc').read_text(encoding='utf-8').replace('\\\n', ' ')
    result = {}
    for key, value in re.findall(r'^(SCCXF|SCCXC)\s*=([^\n]*)', text, re.M):
        result[key] = value.split()
    if set(result) != {'SCCXF', 'SCCXC'}:
        raise RuntimeError('Could not parse the official C and Fortran source lists')
    missing = [name for names in result.values() for name in names if not (src / name).is_file()]
    if missing:
        raise RuntimeError(f'Missing official compilation units: {missing}')
    return result


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--variant', default='optimized', choices=['optimized'])
    parser.add_argument('--toolchain', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--jobs', type=int, default=4)
    args = parser.parse_args()
    if not 1 <= args.jobs <= 16:
        raise SystemExit('--jobs must be in 1..16')
    toolchain = args.toolchain.resolve()
    src = ROOT / 'source'
    if not src.is_dir():
        raise SystemExit(f'Prepared source directory does not exist: {src}')
    binaries = {name: toolchain / 'bin' / f'{name}.exe' for name in ['gcc', 'g++', 'gfortran', 'ar']}
    for name, path in binaries.items():
        if not path.is_file():
            raise SystemExit(f'Missing native compiler tool {name}: {path}')
    for p in [toolchain / 'include/spooles', toolchain / 'lib']:
        if not p.is_dir():
            raise SystemExit(f'Missing dependency directory: {p}')
    out = args.output.resolve()
    logs = out / 'logs'
    logs.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env['PATH'] = str(toolchain / 'bin') + os.pathsep + env.get('PATH', '')
    env['TEMP']=env['TMP']=str(out)
    # GNU make and shell are intentionally not involved.
    versions = {}
    for name, exe in binaries.items():
        result = subprocess.run([str(exe), '--version'], text=True, encoding='utf-8',
                                errors='replace', capture_output=True, env=env)
        if result.returncode:
            raise RuntimeError(f'{name} cannot start: {result.returncode}: {result.stderr}')
        versions[name] = {'version': result.stdout.splitlines()[0], 'path': str(exe), 'sha256': sha(exe)}
    cflags = ['-O2', '-std=gnu11', '-fcommon', '-fopenmp', '-ffp-contract=off',
              '-I' + str(src), '-I' + str(toolchain / 'include/spooles'),
              '-DARCH=Linux', '-D__WIN32', '-DPARDISO', '-DSPOOLES', '-DUSE_MT=1',
              '-DARPACK', '-DMATRIXSTORAGE', '-DNETWORKOUT',
              '-Wno-incompatible-pointer-types', '-Wno-implicit-function-declaration',
              '-Wno-return-mismatch']
    fflags = ['-O2', '-fopenmp', '-ffp-contract=off', '-fallow-argument-mismatch', '-cpp']
    host_cflags = ['-O2', '-fopenmp', '-std=gnu11', '-ffp-contract=off',
                   '-D__USE_MINGW_ANSI_STDIO=0', '-Wall', '-Wextra']
    cppflags = ['-O2', '-fopenmp', '-std=gnu++17', '-ffp-contract=off',
                '-D__USE_MINGW_ANSI_STDIO=0', '-Wall', '-Wextra']
    libs = ['-Wl,-Bstatic', '-lstdc++', '-Wl,-Bdynamic', '-L' + str(toolchain / 'lib'), '-lspoolesMT', '-lspooles', '-larpack',
            '-lopenblas', '-lwinpthread', '-lgomp', '-lquadmath', '-lm']
    # Keep local paths out of executable strings and strip inherited debug sections.
    for flags in (cflags, fflags, host_cflags, cppflags):
        for folder, tag in ((ROOT, 'native'), (toolchain, 'ucrt64')):
            for prefix in (str(folder), folder.as_posix()):
                flags.append('-ffile-prefix-map=' + prefix + '=' + tag)
    listing = source_lists(src)
    # 2.24 lists buildinfo.o separately from SCCXC in its Makefile.
    cc_extra = ['buildinfo.c', '../local_trace.c','ccx_native_bridge.c', '../ccx_element_host.c', '../ccx_results_host.c', '../frd_fast_writer.cpp', '../ccx_fast_input.cpp', '../ccx_fast_input.f', '../contact_capture.c', '../contact_parallel.cpp', '../near_capture.cpp', '../near_bvh.cpp', '../near_fast.cpp', '../symbolic_clique.cpp', '../contact_scatter.cpp', '../ccx_contact_packet.cpp', '../contact_batch_host.cpp']
    if (src / 'ccx_phase_profile.c').exists():
        cc_extra.append('ccx_phase_profile.c')
    source_names = listing['SCCXF'] + listing['SCCXC'] + cc_extra
    if len(set(source_names)) != len(source_names):
        raise RuntimeError('Duplicate sources in the compilation unit list')
    units = source_names + ['ccx_2.24.c']
    headers = {str(p.relative_to(ROOT)): sha(p) for p in sorted(list(src.glob('*.h')) + list(ROOT.glob('*.h')) + list(ROOT.glob('*.hpp')) + [src / 'gauss.f', src / 'xlocal.f'])}
    fingerprint_base = json.dumps({'relative_inputs': True, 'versions': versions, 'cflags': cflags, 'fflags': fflags,
                                   'host_cflags': host_cflags, 'cppflags': cppflags,
                                   'headers': headers}, sort_keys=True)
    start = time.perf_counter()
    stats = {'compiled': 0, 'cached': 0}

    def compile_unit(name):
        source = src / name
        if not source.is_file():
            raise RuntimeError(f'Missing official source file {source}')
        obj = out / (source.name + '.o')
        record = out / (source.name + '.build.json')
        fingerprint = hashlib.sha256((fingerprint_base + name + sha(source)).encode()).hexdigest()
        if name != 'buildinfo.c' and obj.exists() and record.exists():
            metadata = json.loads(record.read_text(encoding='utf-8'))
            if metadata.get('fingerprint') == fingerprint and metadata.get('object_sha256') == sha(obj):
                return 'cached', name
        compiler = binaries['gfortran' if source.suffix in ('.f', '.f90') else 'g++' if source.suffix == '.cpp' else 'gcc']
        flags = (fflags if source.suffix in ('.f', '.f90') else cppflags if source.suffix == '.cpp'
                 else host_cflags if source.parent.resolve() == ROOT.resolve() else cflags)
        command = [str(compiler)] + flags + ['-c', name, '-o', str(obj)]
        run_logged(command, logs / (source.name + '.log'), src, env)
        record.write_text(json.dumps({'fingerprint': fingerprint, 'object_sha256': sha(obj),
                                      'command': command}, indent=2), encoding='utf-8')
        return 'compiled', name

    print(json.dumps({'event': 'build_start', 'variant': args.variant, 'units': len(units),
                      'jobs': args.jobs, 'compiler': versions['gcc']['version']}, ensure_ascii=False), flush=True)
    pool = ThreadPoolExecutor(max_workers=args.jobs)
    futures = [pool.submit(compile_unit, name) for name in units]
    try:
        for i, future in enumerate(as_completed(futures), start=1):
            status, name = future.result()
            stats[status] += 1
            if i % 50 == 0 or i == len(units):
                print(json.dumps({'event': 'compile_progress', 'completed': i, 'total': len(units),
                                  'last': name, **stats}), flush=True)
    except Exception:
        for future in futures:
            future.cancel()
        pool.shutdown(wait=True, cancel_futures=True)
        raise
    else:
        pool.shutdown(wait=True)

    archive = out / 'ccx_2.24.a'
    if archive.exists():
        archive.unlink()  # Recreate rather than retain objects no longer listed.
    response = out / 'archive.rsp'
    # Native Windows has a bounded command-line length. GNU binutils supports
    # response files; forward slashes avoid backslash escaping inside quotes.
    response.write_text('\n'.join('"' + (out / (Path(n).name + '.o')).as_posix() + '"'
                                   for n in source_names), encoding='utf-8', newline='\n')
    run_logged([str(binaries['ar']), 'rcs', str(archive), '@' + str(response)],
               logs / 'archive.log', src, env)
    exe = out / f'ccx_native_{args.variant}.exe'
    run_logged([str(binaries['gfortran']), '-fopenmp', '-Wl,-s,--no-insert-timestamp', '-o', str(exe),
                str(out / 'ccx_2.24.c.o'), str(archive)] + ['-Wl,--wrap=near3d_'] + libs,
               logs / 'link.log', src, env)
    report = {
        'built_utc': datetime.datetime.now(datetime.timezone.utc).isoformat(),
        'variant': args.variant, 'exe': str(exe), 'exe_sha256': sha(exe),
        'elapsed_seconds': time.perf_counter() - start, 'stats': stats,
        'tools': versions, 'cflags': cflags, 'fflags': fflags, 'libraries': libs,
        'host_cflags': host_cflags, 'cppflags': cppflags,
        'source_sha256': {n: sha(src / n) for n in units}, 'header_sha256': headers,
        'runtime_verified': False
    }
    (out / 'build_result.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
    print(json.dumps({k: report[k] for k in ['variant', 'exe', 'exe_sha256', 'elapsed_seconds', 'runtime_verified']},
                     ensure_ascii=False), flush=True)


if __name__ == '__main__':
    main()
