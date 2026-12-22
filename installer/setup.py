# SPDX-License-Identifier: GPL-2.0-only
"""Local builds of the reviewed v1.1.0 patch kit. Launched by the Windows UI."""
import argparse, concurrent.futures, hashlib, json, os, re, shutil, subprocess
import sys, tarfile, time, traceback, urllib.request, zipfile, threading, struct
from pathlib import Path

RUN = Path(__file__).resolve().parent
WORK = RUN.parent.parent
CACHE = WORK / "cache"
LOCK = json.loads((RUN / "lock.json").read_text())
WIN = Path(os.environ["SystemRoot"])
SYSTEM = WIN / "System32"
PYTHON = Path(sys.executable)
KIT = RUN / "kit" / "CCX-PPM-1.1.0"
BUILD = RUN / "src"
APP = RUN / "app"
CUDA = ("cuda_nvcc","cuda_cccl","cuda_cudart","libcublas","libcusparse","libnvjitlink","cuda_nvrtc")
DLLS = ("cudart64_12.dll","cublas64_12.dll","cublasLt64_12.dll","cusparse64_12.dll",
        "nvJitLink_120_0.dll","nvrtc64_120_0.dll","nvrtc-builtins64_129.dll")

io_lock=threading.Lock()
def log(*parts):
    with io_lock: print(*parts,flush=True)

def sha(path):
    with path.open("rb") as f:
        return hashlib.file_digest(f,"sha256").hexdigest()

def acquire(label):
    url,check=LOCK[label]
    name=url.rsplit("/",1)[-1]
    dest=CACHE/name
    if dest.exists() and dest.is_file() and sha(dest)==check:
        log("Verified cached",name)
        return dest
    if dest.exists():
        raise ValueError("Bad cached file. Move it aside and retry: "+str(dest))
    part=RUN/(name+".part")
    for attempt in range(3):
        try:
            link=url.replace("repo.msys2.org","mirror.msys2.org") if attempt==1 else url
            log("Downloading",name)
            req=urllib.request.Request(link,headers={"User-Agent":"PrePoMaxHighSpeed/1.2.0"})
            with urllib.request.urlopen(req,timeout=180) as src,part.open("wb") as out:
                if not src.url.lower().startswith("https://"):
                    raise ValueError("Expected an HTTPS redirect")
                total=0
                while data:=src.read(1024*1024):
                    out.write(data)
                    total+=len(data)
                    if total>700*1024*1024:
                        raise ValueError("Unexpected package size")
                    if total%(64*1024*1024)==0:
                        log(name,total//1048576,"MiB")
            if sha(part)!=check:
                raise ValueError("SHA-256 mismatch for "+name)
            part.rename(dest)
            return dest
        except (OSError,ValueError) as exc:
            if attempt==2:
                raise RuntimeError("Could not download and verify "+url+" 窶｢ "+str(exc)) from exc
            time.sleep(2+attempt)
            log("Retrying",name)
    raise AssertionError()

def unpack(path,folder,strip=False):
    with zipfile.ZipFile(path) as z:
        for item in z.infolist():
            if item.is_dir(): continue
            rel=item.filename.split("/")
            if strip: rel=rel[1:]
            if not rel or any(x in ("",".","..") or re.search(r"[:\\]",x) for x in rel):
                raise ValueError("Unsafe archive path")
            target=folder.joinpath(*rel)
            target.parent.mkdir(exist_ok=True,parents=True)
            with z.open(item) as src,target.open("wb") as out:
                shutil.copyfileobj(src,out,1024*1024)

def run(*args,cwd=RUN):
    subprocess.run([str(x) for x in args],cwd=cwd,check=True)

def python(*args):
    run(PYTHON,"-X","utf8","-B","-u",*args)

def toolchain():
    log("Preparing the private C, C++ and Fortran toolchain")
    packages=[]
    for line in (KIT/"source/gpu/msys2-packages.sha256").read_text().splitlines():
        digest,name=line.split()
        LOCK[name]=["https://repo.msys2.org/mingw/ucrt64/"+name,digest]
        packages.append(name)
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for path in pool.map(acquire,packages):
            with tarfile.open(path,mode="r|zst") as tar:
                for m in tar:
                    if not (m.isreg() or m.islnk()) or not m.name.startswith("ucrt64/"): continue
                    if ".." in m.name.split("/") or ":" in m.name or "\\" in m.name:
                        raise ValueError("Unsafe toolchain path")
                    dest=RUN/m.name
                    dest.parent.mkdir(exist_ok=True,parents=True)
                    if m.islnk():
                        source=(RUN/m.linkname).resolve(strict=True)
                        if not source.is_relative_to(RUN/"ucrt64") or not source.is_file():
                            raise ValueError("Invalid toolchain hard link")
                        shutil.copyfile(source,dest)
                        continue
                    with tar.extractfile(m) as src, dest.open("wb") as out:
                        shutil.copyfileobj(src,out)
    return RUN/"ucrt64"

def find_vc():
    pf=Path(os.environ["ProgramFiles(x86)"])
    vswhere=pf/"Microsoft Visual Studio/Installer/vswhere.exe"
    dirs=[]
    if vswhere.is_file():
        out=subprocess.check_output([vswhere,"-version","[17.0,18.0)","-products","*","-requires",
                    "Microsoft.VisualStudio.Component.VC.Tools.x86.x64","-property","installationPath","-utf8"])
        dirs=[Path(z) for z in out.decode("utf-8-sig").splitlines() if z.strip()]
    for root in [pf,Path(os.environ["ProgramFiles"])]:
        for edition in ["BuildTools","Community","Professional","Enterprise"]:
            dirs.append(root/"Microsoft Visual Studio/2022"/edition)
    for folder in dirs:
        bat=folder/"VC/Auxiliary/Build/vcvars64.bat"
        if bat.is_file() and any(folder.glob("VC/Tools/MSVC/*/bin/Hostx64/x64/cl.exe")):
            return bat

def compiler(permit):
    vc=find_vc()
    if not vc:
        if not permit:
            raise RuntimeError("Visual Studio 2022 C++ tools are required. Use Apply to start Microsoft setup.")
        log("Checking Microsoft Build Tools installer signature")
        installer=acquire("vs")
        os.environ["HS_BOOTSTRAP"]=str(installer)
        run(SYSTEM/"WindowsPowerShell/v1.0/powershell.exe","-NoProfile","-NonInteractive","-Command",
            "$s=Get-AuthenticodeSignature -LiteralPath $env:HS_BOOTSTRAP; "
            "if ($s.Status -ne 'Valid' -or $s.SignerCertificate.Subject -notmatch '^CN=Microsoft Corporation,') {exit 1}")
        log("Starting Microsoft setup. Approve the Windows prompt. A restart may be needed.")
        code=subprocess.run([installer,"--wait","--norestart","--passive","--add",
                           "Microsoft.VisualStudio.Workload.VCTools","--includeRecommended"]).returncode
        if code==3010: raise RuntimeError("Restart Windows after Microsoft setup, then click Apply again.")
        vc=find_vc()
        if code or not vc:
            raise RuntimeError("Microsoft setup returned "+str(code)+". Install VS 2022 Desktop development with C++ and Windows SDK, then retry.")
    log("Loading Microsoft x64 compiler",vc)
    os.environ["VC_ENV"]=str(vc)
    env=subprocess.check_output('cmd.exe /d /u /v:off /c call "%VC_ENV%" >nul && set',
                          executable=str(SYSTEM/"cmd.exe"),cwd=RUN).decode("utf-16le")
    for line in env.splitlines():
        if "=" in line and not line.startswith("="):
            k,v=line.split("=",1)
            os.environ[k]=v
    if not shutil.which("cl.exe") or not os.environ.get("WindowsSdkDir"):
        raise RuntimeError("Install the Windows SDK and x64 C++ workload in Visual Studio Installer.")
    os.environ["VC_ENV"]=str(vc)

def cuda_ready(root):
    return (root/"bin/nvcc.exe").is_file() and all((root/"bin"/d).is_file() for d in DLLS)

def cuda():
    root=Path(os.getenv("CUDA_PATH_V12_9") or Path(os.environ["ProgramFiles"])/"NVIDIA GPU Computing Toolkit/CUDA/v12.9")
    if not cuda_ready(root):
        log("Installing CUDA 12.9 components in this private workspace")
        root=RUN/"cuda"
        with concurrent.futures.ThreadPoolExecutor(3) as pool:
            for path in pool.map(acquire,CUDA):
                unpack(path,root,True)
    if not cuda_ready(root): raise RuntimeError("Incomplete CUDA 12.9 installation")
    os.environ["CUDA_PATH_V12_9"]=str(root)
    log("Using CUDA 12.9 in",root)
    unpack(acquire("cudss"),RUN/"dss",True)
    return RUN/"dss"

def prepare_profiles():
    # Edit a recognized stock solver record and the factory thread default. Never deserialize user settings here.
    b=(APP/"settings.bin").read_bytes()
    old=rb"#\Solver\ccx_dynamic.exe"
    record=bytes([len(old)])+old
    if b.count(record)!=1:
        raise ValueError("Expected the default Solver path. Select a fresh extraction of PrePoMax 3.0.0.")
    # In an unmodified 3.0.0 profile the worker count follows the
    # working-directory string and a flag byte and precedes the solver string record.
    start=b.index(record)
    off=start-9
    if off>6 and b[start-5]==6 and b[off-7:off]==b"#\\Temp\x00" and b[off:off+4]==struct.pack("<i",1):
        threads=min(16,os.cpu_count() or 1)
        b=b[:off]+struct.pack("<i",threads)+b[off+4:]
        log("Default threads for new jobs in the private profiles:",threads)
    for name,exe in [("cpu",rb"#\SolverCPU\CCX_CPU.exe"),("v100",rb"#\SolverV100\CCX_Auto.exe")]:
        if not (APP/exe.decode()[2:]).is_file(): continue
        profile=b.replace(record,bytes([len(exe)])+exe)
        (APP/("patch-"+name+".bin")).write_bytes(profile)

def apply(opts):
    log("Checking the original solver and downloading the pinned source archive")
    sys.path.insert(0,str(KIT/"tools"))
    import install
    stock=opts.stock.resolve(strict=True)
    install.check_stock(stock)
    if WORK.is_relative_to(stock) or stock.is_relative_to(WORK):
        raise ValueError("The stock folder and workspace must be separate.")
    if not (stock/"settings.bin").is_file() or rb"#\Solver\ccx_dynamic.exe" not in (stock/"settings.bin").read_bytes():
        raise ValueError("Use a fresh extraction of PrePoMax 3.0.0 with its original settings.bin.")
    python(KIT/"restore_sources.py","--archive",acquire("ccx"),"--out",BUILD)
    compiler(opts.permit_vs)
    tc=toolchain()
    extra=[]
    if opts.gpu:
        extra=["--cudss",cuda()]
    log("Building the solver locally. Keep this window open.")
    python(BUILD/"build_and_install.py","--mode","both" if opts.gpu else "cpu","--stock",stock,
           "--work",RUN/"comp","--out",APP,"--toolchain",tc,"--jobs",min(12,max(1,(os.cpu_count() or 2)-1)),*extra)
    prepare_profiles()
    install.check_stock(stock)
    if opts.gpu:
        (RUN/"cuda.txt").write_text(os.environ["CUDA_PATH_V12_9"],encoding="utf8")
        log("Verifying the V100 driver and runtime")
        run(APP/"SolverV100/CCX_V100.exe","--probe-v100")
    return APP

def main():
    p=argparse.ArgumentParser()
    p.add_argument("--stock",type=Path)
    p.add_argument("--previous")
    p.add_argument("--model",choices=["Flexure","Plate","Flange","Beam","Contact"],default="Flexure")
    p.add_argument("--gpu",action="store_true")
    p.add_argument("--permit-vs",action="store_true")
    opts=p.parse_args()
    for k in list(os.environ):
        if k.startswith(("CCX_","PASTIX_","OMP_","MKL_","OPENBLAS_")) or k in ("CUDA_VISIBLE_DEVICES","CL","_CL_","LINK","_LINK_"):
            del os.environ[k]
    os.environ["OPENBLAS_NUM_THREADS"]="1"
    os.environ["VSLANG"]="1033"
    os.environ["PATH"]=os.pathsep.join(map(str,[SYSTEM,WIN,SYSTEM/"Wbem",SYSTEM/"WindowsPowerShell/v1.0"]))
    os.environ["TEMP"]=os.environ["TMP"]=str(RUN)
    log("Checking the v1.1.0 kit and numerical verification tools")
    unpack(acquire("kit"),RUN/"kit")
    python(KIT/"tools/integrity.py")
    unpack(acquire("numpy"),PYTHON.parent)
    if opts.previous:
        if not re.fullmatch("[0-9a-f]{12}",opts.previous): raise ValueError("Invalid installation ID")
        prior=RUN.parent/opts.previous
        app=prior/"app"
        if opts.gpu:
            os.environ["CUDA_PATH_V12_9"]=(prior/"cuda.txt").read_text(encoding="utf8")
    else:
        app=apply(opts)
    log("Comparing elapsed time, numerical outputs and solver history.")
    python(RUN/"bench.py","--kit",KIT,"--app",app,"--out",RUN/"report","--model",opts.model,
           *(["--gpu"] if opts.gpu else []))
    log("Verification passed.")
    # New session only. Never walk or remove the selected stock or application tree.
    for label in ("comp","src","dss","ucrt64","kit"):
        scratch=RUN/label
        if (RUN.parent.name=="runs" and re.fullmatch("[0-9a-f]{12}",RUN.name)
            and scratch.is_dir() and not scratch.is_junction() and not scratch.is_symlink()
            and scratch.resolve().parent==RUN and scratch.resolve().name==label):
            try: shutil.rmtree(scratch)
            except OSError: log("Retained temporary files under",scratch)

if __name__=="__main__":
    try:
        main()
    except Exception as e:
        traceback.print_exc()
        log("STOPPED:", "A build or test command failed. See the first error in setup.log." if isinstance(e,subprocess.CalledProcessError) else e)
        sys.exit(1)
