# Rebuild and reproduce on Windows x64

This is a source experiment for CalculiX CrunchiX 2.24. Work in a disposable directory with short paths. Use an empty output directory for each build and test. Keep the reconstructed upstream trees and linked programs private. Read [the notices](LICENSE.md) first.

View the [timing and accuracy tables](results/README.md), [model inputs](models) and [review map](changes/README.md).

For a CPU-only quick start, see [the preview guide](precision/README.md). The original [review experiment](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/tree/d799588fb91ca86a99630342a288d9b65133cd4f) contains the exact sources used for the earlier three-way timings in results/. This branch changes the CPU solver.

## Environment

- The measurement host ran Windows x64 build 26300, a Ryzen 9 3950X (16 cores, 32 logical processors), 64 GiB RAM and a Tesla V100-SXM2-16GB, driver 576.57. The other GPU was excluded. This is a tested configuration, not a minimum specification. Check local RAM and disk space before using the larger decks.
- Use 64-bit Python 3.13.9 and the x64 Native Tools Command Prompt of VS 2022 Build Tools (MSVC 14.44, C++ desktop tools, Windows SDK). No global compiler flag changes. To reproduce monitoring and field comparison, use a Python environment with NumPy 2.3.5 and pywin32 311.
- Get the **official [2.24 source archive](https://www.dhondt.de/ccx_2.24.src.tar.bz2)** separately. SHA-256 is `aacf7a861a3612f742171dfbe6e3dbecf4b1b59ddd1188f3a45fd51b25639005`. Do not substitute a development checkout.
- Use a clean local Windows distribution of [PrePoMax 3.0.0](https://prepomax.fs.um.si/). Keep its unmodified default settings and sample geometry. It supplies the matching oneMKL 2022.2.1 and OpenMP runtimes, checked against [base.json](tools/base.json). The reference is compiled from the official 2.24 archive. The solver bundled with the application is never used as a timing reference.
- Use the MSYS2 UCRT64 toolchain. See [CPU prerequisites](source/cpu/README.md) and the [26 measured package hashes](source/gpu/msys2-packages.sha256). The tested builds use GCC and gfortran 16.2.0, OpenBLAS, ARPACK and SPOOLES. Use LP64 with 32-bit solver indices. The reference header helper retrieves a hash-checked Intel mkl-include wheel and extracts headers locally. A previously obtained copy of that exact wheel can be placed in the target header folder before running the helper.
- V100 runs additionally need [CUDA 12.9](https://developer.nvidia.com/cuda-toolkit-archive) with nvcc 12.9.86, cuBLAS, cuSPARSE, NVML and cuDSS 1.0.0.35 for CUDA 12 on Windows x64. The cuDSS archive SHA-256 is `7d3f5c0bbd80a2b425d5780fadd6002f9fa4207e99829565f458b90b897b01a6`. Point DSS at the extracted directory containing bin, include and lib. See [V100 prerequisites and dependency checks](source/gpu/README.md). No GPU is required to compile the reference and CPU variants.

## Source preparation and build

Start a fresh x64 Native Tools Command Prompt. This example assumes the branch, source tarball and dependencies reside under D:\ccx. Adjust only the paths as needed. Use an empty work location outside the repository.

```bat
cd /d D:\ccx
git clone --single-branch --branch ccx-2.24-precision https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100.git review
set "B=D:\ccx\build"
set "APP=D:\ccx\PrePoMax-3.0.0"
set "TC=D:\msys64\ucrt64"
set "DSS=D:\ccx\libcudss-windows-x86_64-1.0.0.35_cuda12-archive"
python -m pip install numpy==2.3.5 pywin32==311
python -B review\restore_sources.py --archive ccx_2.24.src.tar.bz2 --out D:\ccx\work
cd /d D:\ccx\work
python -B tools\mkl_headers.py "%B%\headers"
python -B tools\build_reference.py --src reference --toolchain "%TC%" --mkl-include "%B%\headers" --app "%APP%" --out "%B%\ref" --jobs 8
python -B source\cpu\build_cpu.py --app "%APP%" --toolchain "%TC%" --output "%B%\cpu" --jobs 8
python -B source\gpu\build.py --toolchain "%TC%" --cudss "%DSS%" --out "%B%\gpu" --jobs 8
```

Check each exit code before continuing. Restoration verifies the archive, every hunk and every reconstructed upstream file. Expect 1,200 upstream CPU files including 38 modified and 1,186 V100 files including 33 modified. The GPU build omits unused upstream files. The CPU and GPU trees are independent. Do not apply the patches on top of each other. Check [the build inventories](results/builds.json) for the local machine used here. Source paths, embedded build times and compiler versions can affect program hashes. Never replace package checks with hashes from an unknown build.

## Timed comparison

Stage into a new test copy. The script verifies the original files before making the copy. Close competing workloads and leave the V100 idle. From the same working directory and prompt run

```bat
set "DEST=%B%\app"
python -B tools\stage_app.py --app "%APP%" --stock "%B%\ref\bin" --cpu "%B%\cpu\payload\SolverCPU" --v100 "%B%\gpu\payload\SolverV100" --out "%DEST%"
python -B tools\run.py --stock "%DEST%\SolverStock\ccx_2.24.exe" --cpu "%DEST%\SolverCPU\CCX_CPU.exe" --v100 "%DEST%\SolverV100\CCX_Auto.exe" --out "%B%\timed" --threads 16 --rounds 2 --models Flexure Plate Flange Beam Contact
python -B tools\verify.py --out "%B%\timed" --rounds 2
python -B tools\repeat.py --out "%B%\timed"
python -B tools\export_review.py --runs "%B%\timed" --out "%B%\tables"
```

For a short CPU-only check, pass just --stock and --cpu to run.py and append `--models Flexure`. Use `--models Flexure --modes cpu` in verify.py. The repeat and export tools above expect the complete matrix. Re-run a failed test in a fresh folder. Preserve original failures. The timing and validation rules are in [METHOD.md](METHOD.md).

## Additional checks outside the timed runs

The CPU launcher in this branch already accepts matched pressure records on eligible linear decks. Do not apply the pressure patch twice. Test with a second, pristine application copy.

```bat
python -B tools\stage_app.py --app "%APP%" --stock "%B%\ref\bin" --cpu "%B%\cpu\payload\SolverCPU" --v100 "%B%\gpu\payload\SolverV100" --out "%B%\ui"
python -B tools\app_check.py --app "%B%\ui" --out "%B%\readback"
python -B tools\probe.py --build "%B%\ref" --toolchain "%TC%" --runs "%B%\timed" --out "%B%\probe"
python -B tools\symbolic.py --cpu "%DEST%\SolverCPU\CCX_CPU.exe" --runs "%B%\timed" --out "%B%\symbolic"
python -B tools\tetra.py --solver "%DEST%\SolverV100\CCX_Auto.exe" --build "%B%\gpu" --work "%B%\tetra"
```

Use Python with assertions enabled. app_check.py runs the PrePoMax Python API on the bundled STEP beam and reads the results back using the application. Keep the tested pristine default settings. The script writes new profile files only in the test copy. probe.py relinks the stock object files with an independent linear residual observer for two small cases. symbolic.py compares CPU repeat policy off and on. tetra.py checks one quadratic tetrahedron against its analytic solution. A separate [out-of-core experiment](changes/OOC.md) is optional and excluded from all speed ratios.

