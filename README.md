# CalculiX 2.24 for PrePoMax 3.0.0 · CPU + NVIDIA

[**Download the Windows source kit (ZIP)**](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/archive/refs/heads/ccx-2.24-cpu-nvidia.zip) · [Setup](GPU.md) · [All 30 timings and time splits](results/gpu.md) · [Excel](results/cpu-gpu.xlsx) · [日本語](Japanese.md)

An independent experimental build. Choose the **CPU** installer for the simplest setup. Choose **CPU + NVIDIA** to add automatic selection for static PARDISO jobs. Both include CPU trial6. The original PrePoMax installation stays unchanged.

## Start on Windows x64

1. Extract the ZIP into a short writable folder. Have PrePoMax 3.0.0 installed. For the GPU option, first install [CUDA Toolkit 12.9 and Visual Studio 2022 C++ tools](GPU.md).
2. Run one installer below and select your existing PrePoMax folder. The first run downloads verified dependencies, builds locally and checks a beam. Allow several minutes.
3. In PrePoMax, save the old path under **Tools → Settings → Solver → CalculiX executable** and select the path printed by the installer. Check job-specific overrides.

| Choice | Double-click | Select in PrePoMax |
|---|---|---|
| CPU only | `Try_CalculiX_224.cmd` | `solver/ccx-auto-launch.exe` |
| CPU + NVIDIA | `Try_NVIDIA_GPU.cmd` | `SolverGPU/CCX_Auto.exe` |

The beam should give **0.040 mm** and **42 MPa**. GPU setup also checks automatic CPU selection and a forced GPU solve. Keep the generated folders together. Select the previous executable to switch back.

## Which is faster?

On the test machine the 3070 was faster than trial6 in all six inputs above 50,000 equations. Trial6 was faster than the 3070 on the other 24. These single runs include startup and output. Model size alone is insufficient to choose a solver.

**Seconds from launch to exit.** Ryzen 9 3950X, 16 threads requested. Each row uses the same input for all measured versions. The 3070 results come from the earlier F build used to develop this port.

| Model | Stock CPU | CPU trial6 | RTX 3070 | RTX 5070 estimate* |
|---|---:|---:|---:|---:|
| Flange † | 60.760 | 65.374 | **24.425** | 19.512 |
| Beam | 64.405 | 64.793 | **31.797** | 24.285 |
| Cantilever 28 | 11.262 | 8.811 | **2.600** | 2.460 |
| Cantilever 22 | 3.926 | 3.333 | **1.601** | 1.542 |
| Plate | 1.887 | 1.996 | **1.431** | 1.360 |
| Flexure | 2.885 | 3.005 | **1.556** | 1.492 |
| hueeber1_mortar | 3.860 | **3.052** | 3.604 | 3.572 |
| changefric | 10.041 | **0.330** | 27.447 | 27.252 |

\* **Desktop RTX 5070 is a what-if calculation.** No 5070 was tested. Only the recorded numerical factorization and solve intervals are scaled by the 1.5× memory bandwidth ratio. The rest is fixed. See [assumptions and split times](results/gpu.md).

† Two near-zero transverse reactions in Flange differed beyond the pointwise tolerance. For the full set, 23 inputs passed both checks, six had pointwise differences and one mixed-precision friction case exceeded the group tolerance. Repeating that case in FP64 passed. Always compare stresses, reactions, displacements and convergence on your own model.

### Preparation and remaining calculation

[View both tables](results/gpu.md) · [Download time splits (CSV)](results/preparation-and-compute.csv) · [Download total times (CSV)](results/cpu-gpu.csv)

The automatic launcher can select trial6 for small meshes, recognized unsupported procedures or an unavailable GPU. Forced GPU tests are identified in the CSV. Check the log for `backend=CPU` or `backend=GPU`. Avoid reusing an old result directory. There is no automatic CPU retry after a solver starts.

[GPU build and device details](gpu/README.md) · [CPU build](BUILD.md) · [Previous 55 CPU comparisons](results/README.md) · [Licenses](LICENSE.md) · [GPU notices](gpu/LICENSES.md)

This is a source and patch distribution. The ZIP excludes vendor software, precompiled executables, DLLs and private models. Obtain external components under their own terms. This project is independent of CalculiX, PrePoMax and NVIDIA.
