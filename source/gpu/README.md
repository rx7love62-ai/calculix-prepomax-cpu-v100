# CalculiX 2.24 for Tesla V100 on Windows x64

This is an independent, AI-assisted solver modification for static PARDISO
analyses with PrePoMax 3.0.0. It uses the 2.24 source and launches only its
own modified 2.24 core. The stock installation supplies runtime libraries.
Review [LICENSES.md](LICENSES.md) and [the change record](CHANGES.md).

## Prepare the source

Follow the [kit instructions](../../README.md) with the
[official CalculiX 2.24 archive](https://www.dhondt.de/ccx_2.24.src.tar.bz2).
From the kit root in Windows Command Prompt, with the downloaded archive
in that directory, choose a new destination and run

```bat
python -B restore_sources.py --archive ccx_2.24.src.tar.bz2 --out ..\ccx-work
cd /d ..\ccx-work\source\gpu
```

## Prerequisites

1. Install Python 3.11 or later for Windows x64. Only the standard library is used.
2. Install [Microsoft Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/downloads/)
   with Desktop development with C++, MSVC v143 x64 and a Windows SDK. The original toolchain
   used MSVC 19.44.35228.0. Install the
   [Visual C++ x64 runtime](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist).
3. Install the full [CUDA Toolkit 12.9](https://developer.nvidia.com/cuda-toolkit-archive),
   including nvcc, cuBLAS and cuSPARSE. The original toolchain used nvcc 12.9.86. Ensure
   `CUDA_PATH_V12_9` points at the toolkit root. A supported driver and a V100 or
   V100S with compute capability 7.0 are required for GPU execution.
4. From the [NVIDIA cuDSS archive](https://developer.download.nvidia.com/compute/cudss/redist/libcudss/windows-x86_64/)
   obtain `libcudss-windows-x86_64-1.0.0.35_cuda12-archive.zip`. Read the supplied terms
   and extract it locally. Choose the directory containing `include`, `lib` and `bin`.
   The build checks the headers, import library and both DLLs against
   [external.sha256](external.sha256). Use the CUDA 12 variant.
5. Install [MSYS2](https://www.msys2.org/) and use its **UCRT64** environment.
   Follow its update instructions and install the five root packages below in an
   MSYS2 UCRT64 terminal. The GCC package provides the C++ compiler. This is an
   LP64 build with 32-bit solver indices. Use the standard ARPACK and OpenBLAS
   packages. The [SPOOLES package](https://packages.msys2.org/packages/mingw-w64-ucrt-x86_64-spooles)
   must supply both static libraries and the headers.

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-gcc-fortran mingw-w64-ucrt-x86_64-arpack mingw-w64-ucrt-x86_64-openblas mingw-w64-ucrt-x86_64-spooles
```

The checked set used GCC and GNU Fortran 16.2.0-6, binutils 2.47-4, ARPACK 3.9.1-9,
OpenBLAS 0.3.34-1 and SPOOLES 2.2-5. [msys2-packages.sha256](msys2-packages.sha256)
records all 26 original package archive names and SHA-256 digests. MSYS2 is a rolling
distribution. Updated packages may differ. The build warns when an MSYS2 runtime
differs from the checked set. Revalidate numerical results after any toolchain change.

## Build from this folder

In a Windows Command Prompt, set `UCRT64_ROOT` to the MSYS2 ucrt64 folder containing
`bin\gcc.exe` and `CUDSS_ROOT` to the extracted cuDSS directory. Use absolute paths.
If using another Visual Studio 2022 layout, set `VC_ENV` to the full path to
`vcvars64.bat`. The default is Visual Studio 2022 Build Tools. The build launches the CUDA compiler in a separate child environment to avoid inheriting a newer CPU compiler. No unsupported compiler override is used. Run the command below
from the folder containing this README. Choose a new, short, writable, local build
directory outside the source tree. The default job count is four. The range is 1 to 16.

```bat
python build.py --toolchain "%UCRT64_ROOT%" --cudss "%CUDSS_ROOT%" --out "..\v100-build" --jobs 8
```

If the two cuDSS DLLs are stored separately, append `--cudss-bin "%CUDSS_BIN%"`
after setting that variable to their directory. The local 2.24 check used the default layout.
The build rejects nonempty output directories. After a failed build, use a new folder.
Keep the log directory private because compiler diagnostics contain local paths.

| Source or external input | Files under payload/SolverV100 |
| --- | --- |
| certification/source | CCX_Auto.exe and CCX_V100.exe |
| core and core/source | runtime/ccx_gpu_core.exe |
| gpu/bridge.cpp | runtime/ccxgpu.dll |
| gpu/iterative.cu and local headers | runtime/ccxgpu_fp64_iterative.dll |
| direct/ccxgpu.cpp, residual.cu and fgmres.cu | runtime/ccxgpu_inherited.dll |
| assembly/elements.cu and included routines | runtime/ccxelements.dll |
| contact/ccx_contact_gpu_stream.cu and included routines | runtime/ccxcontact.dll |
| UCRT64 bin | runtime/libarpack.dll, libgcc_s_seh-1.dll, libgfortran-5.dll, libgomp-1.dll, libopenblas.dll, libquadmath-0.dll and libwinpthread-1.dll |
| cuDSS bin | runtime/cudss64_1.dll and cudss_mtlayer_vcomp14064_1.dll |

`core/build.py` reads the CalculiX makefile source lists and adds the host units.
The script uses relative compiler inputs and disables floating-point contraction.
`build_modules.cmd` builds the two launchers and five DLLs targeting sm_70.
The top-level script checks all 17 local files after staging and writes their digests
in `payload.sha256`. The script does not redistribute them.

## Local checks

Use a separate application copy. Place the generated `SolverV100` directory
beside `SolverStock` or the original `Solver` directory. The launchers use
`SolverStock` if its `mkl_rt.2.dll` is present. Otherwise they look in `Solver`.
Keep `mkl_rt.2.dll`, `mkl_def.2.dll`, `mkl_core.2.dll`,
`mkl_intel_thread.2.dll` and `libiomp5md.dll` together.
The installed solver executable is never required.

Check device availability from the application directory.

```bat
SolverV100\CCX_Auto.exe --probe-v100
SolverV100\CCX_Auto.exe -v
```

The probe prints `OK` and the selected V100 on success. The separate version
command prints `2.24` and exits with code 201, following the CalculiX version
command convention. Use the probe for an exit-code-zero readiness check.

For normal runs, select `SolverV100\CCX_Auto.exe`. It applies the acceleration
profile, checks the input and dispatches to `CCX_V100.exe`. Supply a top-level
`*STATIC,SOLVER=PARDISO` card. For an input named `job.inp` in the current
folder, the command is

```bat
SolverV100\CCX_Auto.exe -i job
```

Explicit CPU mode and unsupported inputs are rejected. The launcher does not
retry an analysis on a different solver. Individual operations can still run on
the CPU, depending on the element, material, load, contact and solver options.

## Confirm the route

Check exit code zero, `Job finished` and the version in the solver output.
Review the current job's `*.gpu.jsonl` and its standard output and error.
A device selection message by itself confirms only the preflight check.

| Stage | Evidence for the current run |
| --- | --- |
| Job start | `job_started` with `ccx_version` equal to `2.24` and `target` equal to `V100` |
| FP64 cuDSS direct solve | `fp64_solve_device` or `fp64_solve_download` followed by `solve_verified` and `componentwise_verified`. Factorization can be reused. |
| Optional FP64 iterative solve | `iterative_factor_ready` or `iterative_factor_reused_exact_values` followed by accepted verification events carrying `method` and `iterations`. Check for later fallback events. |
| Symbolic matrix construction | `[CCX-GPU-symbolic]` with `result=0` |
| Global assembly | `[CCX-global-assembly]` with `result=0`. Check `pass`, the reported counts and the element operation log. |
| C3D10 stiffness or results | `[CCX-elements] assembly=` or `[CCX-results-GPU] call=` with `mode=on`, positive `gpu_ok` and `consumed`, and zero failures or missing elements. Check fallback counts. |
| C3D10 error estimator | `[CCX-error-GPU]` with `path=gpu` |
| Contact assembly | `[CCX-contact-GPU]` with `committed=1` and positive packet count. `[CCX-contact-parallel]` refers to CPU integration. |

## Verification scope

The local 2.24 native build used 1,190 compilation units. All 17 staged files
were checked against the build inputs or generated binaries. A Tesla
V100-SXM2-16GB completed a one-element C3D10 static check with FP64 cuDSS,
element assembly, displacement and stress output, and error estimation.
All 30 displacement entries agreed with the affine solution to the printed
precision. The largest absolute difference across 24 integration-point stress
entries was below 4e-15. The axial stress was 3 in DAT. FRD reported 2.99997
at the nodes, consistent with the row sum 0.99999 of the upstream C3D10
extrapolation matrix in `extrapolate.f`.

The smoke test covers this linear case only. Compare other inputs to an
independent reference before relying on them. The build emitted CUDA warnings
about future support for older GPU architectures and a code-page warning
in a CUB header. No byte-for-byte build reproducibility, clean-machine test,
other GPU support or independent physical validation is claimed.
