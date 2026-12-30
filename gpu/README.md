# NVIDIA GPU build for CalculiX 2.24

This experimental Windows x64 source kit combines a separate GPU solver with the CPU trial6 build. It contains the [GPU core patch](changes/ccx-2.24-gpu.patch), [matching file hashes](changes/restore.json), host adapters, CUDA modules and launchers. See the [change record](CHANGES.md) and [license notices](LICENSES.md). Keep local builds private.

## Build from an existing CPU trial6 directory

For the complete installation, follow the [main instructions](../README.md). The following optional commands reproduce the GPU step alone from a completed CPU build. Run them in Windows Command Prompt from the kit root. Set `CCX_OUT` to that build directory and `CUDSS_ROOT` to the extracted cuDSS directory.

- Use 64-bit Python 3.11 or later for this step. The top-level installer can supply its own Python.
- Install [Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/downloads/) with Desktop development with C++, MSVC v143 x64 and a Windows SDK. The default location is the 2022 BuildTools installation. For another VS 2022 layout, set `VC_ENV` to the absolute path of `vcvars64.bat`. Install the [Visual C++ x64 runtime](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist).
- Install the full [CUDA Toolkit 12.9](https://developer.nvidia.com/cuda-toolkit-archive) with nvcc, cuBLAS and cuSPARSE. Set `CUDA_PATH_V12_9` to the toolkit root. Execution also needs a compatible NVIDIA driver.
- Use `libcudss-windows-x86_64-1.0.0.35_cuda12-archive.zip` from the [NVIDIA archive](https://developer.download.nvidia.com/compute/cudss/redist/libcudss/windows-x86_64/). Review the supplied terms. Select the directory containing `include`, `lib` and `bin`. If the two cuDSS runtime DLLs are stored separately, append `--cudss-bin "%CUDSS_BIN%"` after setting that variable. The build checks the [external file hashes](external.sha256).
- Keep the CPU build's `upstream`, `toolchain\ucrt64` and `solver` directories together. GPU setup reads the original 2.24 files, UCRT64 tools and five [MKL runtime files](mkl-runtime.json) there. It refuses to overwrite an existing `SolverGPU`.

```bat
python -I -B gpu\build.py --out "%CCX_OUT%" --cudss "%CUDSS_ROOT%" --jobs 8
python -I -B gpu\verify_build.py --out "%CCX_OUT%"
"%CCX_OUT%\SolverGPU\CCX_Auto.exe" --probe-gpu
```

The local GPU build verifies 1,186 upstream files and applies 33 file changes in a new `gpu-build` workspace. It compiles 1,190 native units and rebuilds the two launchers and seven modules. The build checks 19 staged files, including runtime dependencies, before moving `SolverGPU` beside `solver`. `gpu-build/payload.sha256` uses paths relative to the CPU build root. After an interrupted attempt the next build uses a new workspace with a suffix. Build times, paths and PE checksums can differ. The optional verification command checks staged bytes and CUDA machine code using `cuobjdump`. The probe reports readiness and the selected device. Actual computation must be checked separately.

## Device scope

The [shared target list](cuda_targets.h) covers compute capabilities **7.0, 7.5, 8.0, 8.6, 8.9, 9.0, 10.0, 10.1, 10.3, 12.0 and 12.1**. The build requests native CUDA machine code for each listed target, including Blackwell targets. These are compilation targets. A particular driver, board, Windows platform, memory size and cuDSS combination still requires validation. The CUDA build has no AMD or Intel GPU backend. The separate CPU path remains available.

Set `CCX_GPU_DEVICE` to `auto`, a zero-based CUDA-visible index or a full GPU UUID. The default considers visible eligible devices and picks the largest reported total memory, taking the first on ties. It exposes that single GPU to the solver. `CUDA_VISIBLE_DEVICES` also affects the initial list. The legacy `CCX_V100_DEVICE` is read if the new option is empty. Total memory gives no guarantee that the job fits in free memory.

## Routing and overrides

Choose `SolverGPU\CCX_Auto.exe` as the solver in PrePoMax. Keep the sibling `solver` directory. Use copies of known inputs in fresh job folders. For a file named `job.inp` in the current directory, a GPU-only check is

```bat
setlocal
set "CCX_GPU_MODE=gpu"
"%CCX_OUT%\SolverGPU\CCX_Auto.exe" -i job
endlocal
```

| `CCX_GPU_MODE` | Behavior before a solve |
| --- | --- |
| `auto` or unset | CPU trial6 for eligible explicit meshes with 1–14,000 node records, recognized unsupported procedures or solver choices, and failed GPU preflight. The small-mesh test is skipped for includes or generated nodes. Other eligible jobs use the GPU. |
| `cpu` | Request the sibling trial6 launcher directly for a job. |
| `gpu` | Require a compatible device and supported static PARDISO input. Failure is reported without starting a CPU job. |

The GPU path requires a top-level `*STATIC,SOLVER=PARDISO` card. Invalid command lines or scan failures can be rejected. The launchers never retry a started job on the CPU. Individual operations may use host code. The F thresholds were tuned on a single setup and do not guarantee speedups on other systems.

`CCX_GPU_ENGINE` accepts `auto`, `fp64`, `ir` or `gmres`. The legacy `CCX_RTX_ENGINE` is read when the new option is empty. Automatic selection uses the FP64 path for certified systems with 1–89,999 equations. It uses mixed FGMRES for checked hexahedral systems with at least 700,000 equations and either elongation ≥ 3.0 or shape concentration ≥ 0.80. Other cases select the mixed iterative-refinement engine. Mixed precision requires one right-hand side and can fail on difficult or badly scaled problems. The independent original-matrix check uses FP64.

## Check a run

Read the current launcher's `backend=CPU` or `backend=GPU` line and its reason. For GPU jobs check the selected device, `engine=`, successful exit, `Job finished` and the new `job.gpu.jsonl`. The `job_started` record should say `target=NVIDIA` and version 2.24. Check for `solve_verified` and `componentwise_verified` events for completed linear solves. A CPU run leaves any older GPU log untouched. Never use an earlier log to identify the current route. Historical V100 option names and a symbolic-stage message are retained in the original core.

Compare convergence, displacements, reactions and stress output with a separately run reference. Device detection and linear-system residual checks alone cannot establish accuracy of a finite-element model.
