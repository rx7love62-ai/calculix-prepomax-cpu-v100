"""Local x64 build for a separate CPU solver directory. No package downloads."""
from pathlib import Path
import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
BASE = {
    "Solver/libiomp5md.dll": "0d241ed916a83ee68cd126267e29fdec3b75edbb698c07caff846ef20649706d",
    "Solver/mkl_core.2.dll": "83d174ac50acca47d55c8ef4eb020c0a0f07db913e8ac77bd6ae1ac6cddecad7",
    "Solver/mkl_def.2.dll": "cb85b955147659d0f30579f54cf190294266fa5a283477cb659d0906f07795cf",
    "Solver/mkl_intel_thread.2.dll": "8ab5865f5548223bb234c876cb39db9839d24c25c6c66be4d4fae6d85b8dfe1c",
    "Solver/mkl_rt.2.dll": "80d0428fc93e8ecd4fc635bf4d443eef49dc82441726e7ae456ebcdf0b438ccb",
    "Meshers/Netgen/vcomp140.dll": "95d4ce4a6802d1e18b5e0e1722cc30ea72ca7e033f83828f05c0b7b993fe7cbf",
}
RUNTIME = {
    "libarpack.dll": "ac107536c081e2f98a49fe7b5476331784b989efae371d8383afbdbfd96fdf5a",
    "libgcc_s_seh-1.dll": "791ebf66e99c7c1b4ed3666468cec45a0172b4c8942ac6c84c3e9cab3e1b5270",
    "libgfortran-5.dll": "c6efba147926b0897a791d081cbc3c266967e7d63c5b325df5f8f14a3e91b62f",
    "libgomp-1.dll": "ccaf59dc8cff15ace88ab47acd68a5b014167cad8f960e7683466a4c821e41c4",
    "libopenblas.dll": "4b5cbee2aba54a599a031023dcc0d99ebd24988954fe094cf59ed76c004781f6",
    "libquadmath-0.dll": "802010365378b7421a7c3d61dabf2a46d8a3c8b71950ddeb4b5fefb32f117f4c",
    "libwinpthread-1.dll": "a5df05bf091bc2ba0a89f83a60d2049e9d434bb9631fec82faf20ff64a53456a",
}


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check(path, expected):
    if not path.is_file() or sha(path) != expected:
        raise SystemExit(f"Missing or unsupported file: {path}. Expected SHA-256 {expected}")


def run(args, cwd):
    subprocess.run([str(a) for a in args], cwd=cwd, check=True)


def preflight(args):
    if os.name != "nt" or os.getenv("VSCMD_ARG_TGT_ARCH", "").lower() != "x64":
        raise SystemExit("Run in the x64 Native Tools Command Prompt for Visual Studio.")
    for name in ("cl.exe", "link.exe", "lib.exe"):
        if not shutil.which(name):
            raise SystemExit(f"Missing Microsoft tool: {name}")
    if args.output == args.app or args.app in args.output.parents or args.output == HERE or HERE in args.output.parents:
        raise SystemExit("Choose a separate output directory outside the application and source.")
    for name, digest in BASE.items():
        check(args.app / name, digest)
    for name, digest in RUNTIME.items():
        p = args.toolchain / "bin" / name
        if args.allow_runtime_update and p.is_file() and sha(p) != digest:
            print(f"Different UCRT64 runtime: {name} SHA-256 {sha(p)}. Retest this build.", flush=True)
        else:
            check(p, digest)
    if args.iomp_lib and not args.iomp_lib.is_file():
        raise SystemExit("The specified Intel OpenMP import library is missing.")
    for name in ("gcc", "g++", "gfortran", "ar"):
        if not (args.toolchain / "bin" / (name + ".exe")).is_file():
            raise SystemExit(f"Missing UCRT64 program: {name}")
    for name in ("include/spooles", "lib/libspooles.a", "lib/libspoolesMT.a"):
        if not (args.toolchain / name).exists():
            raise SystemExit(f"Missing UCRT64 dependency: {name}")


def msvc(args, obj, dest):
    obj.mkdir(parents=True, exist_ok=True)
    common = ["/nologo", "/O2", "/MT", "/utf-8", "/fp:precise", "/Brepro"]
    cxx = ["cl.exe", *common, "/EHsc", "/std:c++17"]
    src, vector = HERE / "source", HERE / "vector"
    run(["cl.exe", *common, "/W4", "/WX", "/wd4191", "/std:c17", "/DCPU_GRID_ENABLED",
         "/I" + str(src), "/I" + str(vector), "/c", src / "guard.c", src / "factor_cache.c"], obj)
    run([*cxx, "/openmp", "/W4", "/WX", "/c", src / "block_ic.cpp"], obj)
    run([*cxx, "/openmp", "/W3", "/c", src / "global.cpp"], obj)
    for name, arch, target in [
        ("wall_residual.cpp", "SSE2", "wall_residual.obj"),
        ("wall_avx2.cpp", "AVX2", "wall_avx2.obj"),
        ("wall_extra.cpp", "SSE2", "extra_sse.obj"),
        ("wall_extra.cpp", "AVX2", "extra_avx.obj"),
    ]:
        run([*cxx, "/W4", "/WX", "/GL-", "/c", "/arch:" + arch, "/Fo" + target, vector / name], obj)
    iomp = args.iomp_lib
    if not iomp:
        # Only import names are needed. The installed application supplies the runtime.
        iomp = obj / "libiomp5md.lib"
        run(["lib.exe", "/nologo", "/machine:x64", "/def:" + str(HERE / "openmp.def"),
             "/out:" + str(iomp)], obj)
    run(["link.exe", "/nologo", "/DLL", "/nodefaultlib:vcomp", iomp,
         "global.obj", "guard.obj", "factor_cache.obj", "block_ic.obj", "wall_residual.obj",
         "wall_avx2.obj", "extra_sse.obj", "extra_avx.obj", "/Brepro",
         "/OUT:" + str(dest / "ccx_cpu.dll"), "/IMPLIB:ccx_cpu.lib", "/DYNAMICBASE",
         "/NXCOMPAT", "/HIGHENTROPYVA"], obj)
    run([*cxx, "/openmp", "/W4", "/wd4191", "/LD", HERE / "cpu_grid/ccx_cpu_grid.cpp",
         "/link", "/out:" + str(dest / "ccx_cpu_grid.dll"), "/implib:ccx_cpu_grid.lib",
         "/incremental:no", "/Brepro"], obj)


def launcher(obj, dest):
    native = sha(dest / "ccx_cpu_native.exe")
    bridge = sha(dest / "ccx_cpu.dll")
    run(["cl.exe", "/nologo", "/O2", "/EHsc", "/MT", "/W4", "/WX", "/std:c++17",
         "/utf-8", "/Brepro", "/I" + str(HERE / "launcher/certification"),
         '/DCCX_NATIVE_SHA256="' + native + '"', '/DCCX_BRIDGE_SHA256="' + bridge + '"',
         "/Focpu_launcher.obj", "/Fe" + str(dest / "CCX_CPU.exe"),
         HERE / "launcher/cpu_launcher.cpp", "/link", "/Brepro", "/INCREMENTAL:NO"], obj)
    data = (dest / "CCX_CPU.exe").read_bytes()
    if native.encode() not in data or bridge.encode() not in data:
        raise SystemExit("Launcher identity readback failed.")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--app", type=Path, required=True, help="Original PrePoMax 3.0.0 folder (read only)")
    ap.add_argument("--toolchain", type=Path, required=True, help="MSYS2 UCRT64 prefix")
    ap.add_argument("--output", type=Path, required=True, help="Separate local working directory")
    ap.add_argument("--jobs", type=int, default=4, choices=range(1, 17))
    ap.add_argument("--iomp-lib", type=Path, help="Optional x64 libiomp5md.lib import library")
    ap.add_argument("--allow-runtime-update", action="store_true",
                    help="Allow different versions of the seven UCRT64 libraries and print their hashes")
    args = ap.parse_args()
    for name in ("app", "toolchain", "output", "iomp_lib"):
        if getattr(args, name) is not None:
            setattr(args, name, getattr(args, name).resolve())
    preflight(args)
    dest = args.output / "payload/SolverCPU"
    if dest.exists() and any(dest.iterdir()):
        raise SystemExit("Use an output directory with a new or empty payload/SolverCPU folder.")
    dest.mkdir(exist_ok=True, parents=True)
    obj = args.output / "msvc-build"
    native = args.output / "native-build"
    os.environ["TEMP"] = os.environ["TMP"] = str(args.output)
    run([sys.executable, "-B", HERE / "native/build_native.py", "--output", native,
         "--toolchain", args.toolchain, "--jobs", args.jobs], args.output)
    shutil.copyfile(native / "ccx_native_optimized.exe", dest / "ccx_cpu_native.exe")
    msvc(args, obj, dest)
    launcher(obj, dest)
    for p in [args.app / "Meshers/Netgen/vcomp140.dll"] + [args.toolchain / "bin" / n for n in RUNTIME]:
        shutil.copyfile(p, dest / p.name)
        check(dest / p.name, sha(p))
    hashes = {p.name: sha(p) for p in sorted(dest.iterdir()) if p.is_file()}
    if len(hashes) != 12:
        raise SystemExit("Incomplete solver directory.")
    (args.output / "payload-sha256.json").write_text(json.dumps(hashes, indent=2) + "\n", encoding="utf-8")
    print(f"Built {len(hashes)} local files in {dest}. See README.md before testing.")


if __name__ == "__main__":
    main()