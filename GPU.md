# Windows setup

## Before starting

- Windows x64, a clean PrePoMax 3.0.0 folder with the expected solver runtimes and a short writable location with several GB free. The installer builds locally. Keep the output on this computer.
- **CPU only** — use `Try_CalculiX_224.cmd`. It downloads portable Python, official CalculiX source, headers and the MinGW toolchain with integrity checks. [CPU details](BUILD.md)
- **NVIDIA option** — also install [Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/downloads/) with **Desktop development with C++**, MSVC v143 x64 and Windows SDK, [Visual C++ x64 runtime](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist), a compatible NVIDIA driver and the full [CUDA Toolkit 12.9](https://developer.nvidia.com/cuda-toolkit-archive) with nvcc, cuBLAS and cuSPARSE. Reopen the terminal afterwards. AMD and Intel GPUs cannot use the CUDA backend.
- Review the [NVIDIA cuDSS terms](https://developer.download.nvidia.com/compute/cudss/redist/libcudss/LICENSE.txt) and [component notices](gpu/LICENSES.md) before using the NVIDIA installer. It fetches the [Windows CUDA 12 archive](https://developer.download.nvidia.com/compute/cudss/redist/libcudss/windows-x86_64/libcudss-windows-x86_64-1.0.0.35_cuda12-archive.zip) directly from NVIDIA and checks its [published SHA-256](https://developer.download.nvidia.com/compute/cudss/redist/redistrib_1.0.0.json). Set `CUDSS_ROOT` to an existing matching SDK folder if you already have it.

## Install once

Extract the ZIP, double-click **Try_NVIDIA_GPU.cmd** and point the folder picker to PrePoMax 3.0.0 or its Solver folder. It builds stock, trial6 and the GPU program. Look for the beam check, the GPU model name and a successful verified GPU solve. Keep both `solver` and `SolverGPU` together. To use the CPU alone, point PrePoMax to `solver\ccx-auto-launch.exe`. To enable automatic selection, point it to **SolverGPU\CCX_Auto.exe**. Do not select CCX_GPU.exe directly. PrePoMax settings are not edited by the installer.

You can set the destination and CPU build parallelism from Command Prompt. Use a **new** output folder.

~~~bat
Try_NVIDIA_GPU.cmd --prepomax "C:\Apps\PrePoMax 3.0.0" --out "D:\CCX224" --jobs 8
~~~

To add GPU support to your own complete, verified trial6 build, keep its original build tree including upstream, toolchain, solver and demo. Use the new ZIP and point to that build root.

~~~bat
Try_NVIDIA_GPU.cmd --add-gpu "D:\MyExistingTrial6"
~~~

Use `CCX224_CACHE` to choose a private cache path. For a repeat installation after caching all required items, use `--offline`. The bootstrap Python archive must already be in the cache for offline use. A manually supplied cuDSS SDK is checked separately. If a build fails, check the console and build log. Use a fresh output folder for a clean retry. Keep the old configuration until the new one passes.

## Run

In **Tools → Settings → Solver → CalculiX executable**, set the printed path. Check job-level overrides. Run a copy of a known input in its own folder. At the command line, use the base name without .inp.

~~~bat
"D:\CCX224\SolverGPU\CCX_Auto.exe" --probe-gpu
"D:\CCX224\SolverGPU\CCX_Auto.exe" -i job
~~~

**GPU path** — use a supported static procedure with `*STATIC,SOLVER=PARDISO`. A short, explicit mesh of up to 14,000 nodes normally selects CPU. Recognized unsupported procedures also select CPU. Scan errors or unsupported settings may stop a job. If a GPU solve fails after launch, inspect the log and rerun the CPU version in a clean folder. Do not change convergence tolerances to force a pass.

**Device selection** — a multi-GPU installation normally picks the eligible device with the largest total VRAM. For a specific device, set `CCX_GPU_DEVICE` to a CUDA-visible index or full GPU UUID before launching PrePoMax. Use `CCX_GPU_MODE=gpu` to force a supported GPU run or `CCX_GPU_MODE=cpu` for CPU. Use `CCX_GPU_ENGINE=fp64` to request double precision. These settings apply to the launching process and its children. A new Command Prompt starts with your usual settings.

**Verification** — inspect backend, selected device, successful job completion and solve_verified events in the job's .gpu.jsonl log. A successful solve does not guarantee identical stresses or contact history. For small comparison jobs, run FP64 or CPU if mixed precision shows differences. See the [device scope](gpu/README.md) and [recorded accuracy checks](results/gpu.md).

## Build components

- [CPU setup](tools/setup.py) and [CPU patch](patches/ccx-2.24-auto.patch)
- [GPU build](gpu/build.py), [GPU patch](gpu/changes/ccx-2.24-gpu.patch) and [GPU verification](gpu/verify_build.py)
- [Licensing](LICENSE.md) and [GPU component notices](gpu/LICENSES.md)
