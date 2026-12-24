# SPDX-License-Identifier: GPL-2.0-only
"""Private CPU preview. Run Try_CPU_224.cmd on a clean Windows x64 setup."""
from pathlib import Path
import concurrent.futures, hashlib, json, os, re, shutil, subprocess, sys
import tarfile, time, urllib.request

HERE = Path(__file__).resolve().parent
KIT = HERE.parent
OUT = Path.cwd().resolve()
sys.path[:0] = [str(KIT), str(KIT/'tools'), str(HERE)]
import restore_sources, app_check
CACHE = Path(os.environ["CCX224_CACHE"]).resolve()
APP = Path(os.environ["CCX224_APP"]).resolve(strict=True)

def digest(file):
    with file.open('rb') as src:
        return hashlib.file_digest(src, 'sha256').hexdigest()

def check(ok, message):
    if not ok:
        raise ValueError(message)

def get(item):
    url, expected = item
    name = url.rsplit('/',1)[1]
    check(re.fullmatch(r'[-+.a-zA-Z0-9_]+', name), 'Bad package name')
    path = CACHE/name
    if path.exists():
        check(digest(path)==expected, f'Unexpected cached file. Move it aside and retry: {path}')
        return path
    tmp = OUT/(name+'.part')
    for attempt in range(3):
        try:
            link = url.replace('repo.msys2.org','mirror.msys2.org') if attempt==1 else url
            print('Downloading', name, flush=True)
            req = urllib.request.Request(link, headers={'User-Agent':'CCX224-CPU-preview/1'})
            with urllib.request.urlopen(req, timeout=100) as src, tmp.open('wb') as dst:
                check(src.url.lower().startswith('https://'), 'Expected HTTPS')
                while data:=src.read(1048576):
                    dst.write(data)
                    check(dst.tell()<256*1048576, 'Unexpected package length')
            check(digest(tmp)==expected, 'SHA-256 mismatch: '+name)
            with path.open('xb') as dst, tmp.open('rb') as src:
                shutil.copyfileobj(src,dst)
            check(digest(path)==expected, 'Cache readback mismatch')
            return path
        except (OSError, ValueError) as exc:
            if attempt==2:
                raise RuntimeError('Unable to fetch and verify '+url) from exc
            time.sleep(2+attempt)

def tools():
    packages=[]
    for line in (KIT/'source/gpu/msys2-packages.sha256').read_text().splitlines():
        h,name=line.split()
        check(re.fullmatch(r'mingw-w64-ucrt-x86_64-[-+.a-zA-Z0-9_]+\.pkg\.tar\.zst',name), 'Package path')
        packages.append(('https://repo.msys2.org/mingw/ucrt64/'+name,h))
    check(len(packages)==26,'Incomplete toolchain list')
    folder=OUT/'ucrt64'
    folder.mkdir()
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for file in pool.map(get,packages):
            with tarfile.open(file,mode='r|zst') as tar:
                for m in tar:
                    if not (m.isreg() or m.islnk()) or not m.name.startswith('ucrt64/'):
                        continue
                    check(not (':' in m.name or '\\' in m.name or '..' in m.name.split('/')), 'Unsafe path')
                    dest=(OUT/m.name).resolve()
                    check(dest.is_relative_to(folder),'Invalid destination')
                    dest.parent.mkdir(exist_ok=True,parents=True)
                    if m.islnk():
                        source=(OUT/m.linkname).resolve(strict=True)
                        check(source.is_relative_to(folder) and source.is_file(),'Bad hard link')
                        shutil.copyfile(source,dest)
                    else:
                        with tar.extractfile(m) as src, dest.open('wb') as dst:
                            shutil.copyfileobj(src,dst)
    return folder

def main():
    check(OUT!=APP and not OUT.is_relative_to(APP) and not OUT.is_relative_to(KIT)
          and not APP.is_relative_to(OUT), 'Use separate directories')
    check((APP/'settings.bin').is_file() and not (APP/'SolverCPU').exists(),'Need a clean PrePoMax 3.0.0 directory')
    check(shutil.disk_usage(OUT).free>4*1024**3,'Provide at least 4 GiB of free workspace')
    for name,h in json.loads((KIT/'tools/base.json').read_bytes()).items():
        check(digest(APP/name)==h,'Unsupported application file: '+name)
    for line in (KIT/'SHA256SUMS.txt').read_text(encoding='utf8').splitlines():
        h,name=line.split('  ',1)
        check((KIT/name).resolve().is_relative_to(KIT) and digest(KIT/name)==h,'Check archive contents: '+name)
    print('1/4  Copying clean application. The original stays untouched.')
    app=OUT/'PrePoMax'
    shutil.copytree(APP,app)
    app_check.profile(app,'cpu')
    print('2/4  Preparing verified 2.24 sources and compiler packages.')
    archive=get(('https://www.dhondt.de/ccx_2.24.src.tar.bz2',restore_sources.BASE))
    work=OUT/'src'
    restore_sources.restore(archive,work)
    tc=tools()
    print('3/4  Compiling the CPU solver. This may take several minutes.')
    build=OUT/'build'
    subprocess.run([sys.executable,'-I','-B','-X','utf8',work/'source/cpu/build_cpu.py',
                    '--jobs',str(min(8,os.cpu_count() or 2)), '--app',app,'--toolchain',tc,
                    '--output',build], check=True)
    shutil.copytree(build/'payload/SolverCPU',app/'SolverCPU')
    for name,h in json.loads((build/'payload-sha256.json').read_bytes()).items():
        check(digest(app/'SolverCPU'/name)==h, 'Solver copy mismatch')
    print('4/4  Running 3 pairs. Checking linear residuals and exported fields.')
    import compare
    compare.benchmark(app/'SolverCPU/CCX_CPU.exe', OUT/'demo', ['LongTaper','ShortTaper','Axial'], 1)
    shutil.copyfile(HERE/'Start_CPU_224_Precision.cmd',OUT/'Start_CPU_224_Precision.cmd')
    shutil.copyfile(HERE/'Repeat_Benchmark.cmd',OUT/'Repeat_Benchmark.cmd')
    print('Results:', OUT/'demo/report.txt')

if __name__=='__main__':
    main()
