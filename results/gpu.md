# CPU and NVIDIA GPU timings

Windows x64 · Ryzen 9 3950X · 16 threads requested · RTX 3070 8 GB · CalculiX 2.24

**Seconds from launch to exit.** Each row uses byte-identical inputs across all three measured runs. Bold marks the fastest measured time. The RTX 5070 column is a scenario only.

[Total times CSV](cpu-gpu.csv) · [Preparation and remaining work CSV](preparation-and-compute.csv) · [Excel](cpu-gpu.xlsx) · [Setup](../README.md)

## Representative runs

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

† Some individual values exceeded the pointwise tolerance. For Flange, two nearly zero transverse reaction components differed. Both trial6 and the GPU reported 12,000 for the axial component.

### Preparation, estimated seconds

| Model | Stock CPU | CPU trial6 | RTX 3070 | RTX 5070 estimate* |
|---|---:|---:|---:|---:|
| Flange † | 12.460 | 12.512 | 3.517 | 3.517 |
| Beam | 10.404 | 10.288 | 3.624 | 3.624 |
| Cantilever 28 | 2.524 | 2.217 | 0.585 | 0.585 |
| Cantilever 22 | 1.302 | 1.109 | 0.352 | 0.352 |
| Plate | 0.674 | 0.737 | 0.253 | 0.253 |
| Flexure | 0.517 | 0.575 | 0.203 | 0.203 |
| hueeber1_mortar | 0.744 | 0.718 | 0.370 | 0.370 |
| changefric | 0.016 | 0.053 | 0.142 | 0.142 |

### Remaining computation, estimated seconds

| Model | Stock CPU | CPU trial6 | RTX 3070 | RTX 5070 estimate* |
|---|---:|---:|---:|---:|
| Flange † | 48.300 | 52.863 | 20.908 | 15.995 |
| Beam | 54.002 | 54.505 | 28.173 | 20.660 |
| Cantilever 28 | 8.738 | 6.595 | 2.015 | 1.875 |
| Cantilever 22 | 2.624 | 2.224 | 1.249 | 1.190 |
| Plate | 1.213 | 1.259 | 1.178 | 1.107 |
| Flexure | 2.368 | 2.430 | 1.353 | 1.289 |
| hueeber1_mortar | 3.116 | 2.334 | 3.233 | 3.202 |
| changefric | 10.025 | 0.277 | 27.305 | 27.110 |

Preparation runs from creation of the solver log to creation of the initial FRD file after input processing. The rest is elapsed time minus preparation, including assembly, contact work, solving, results and shutdown. File timestamps are approximate. The PrePoMax GUI, geometry and meshing are outside the timing window.

## What the 5070 column means

No RTX 5070 hardware was tested. Desktop reference memory bandwidth is [448 GB/s on the RTX 3070](https://www.nvidia.com/content/PDF/nvidia-ampere-ga-102-gpu-architecture-whitepaper-v2.1.pdf#page=47) and [672 GB/s on the RTX 5070](https://www.nvidia.com/en-us/geforce/graphics-cards/compare/). The scenario assumes 1.50× speed on the recorded numerical factorization and device solve intervals only, with preparation and everything else held fixed. These intervals include some host work and synchronization. Actual scaling can be smaller, zero, negative or larger.

For a measured total T and a sum G of non-overlapping factor and solve calls, the [Amdahl estimate](https://docs.nvidia.com/cuda/cuda-c-best-practices-guide/index.html#strong-scaling-and-amdahls-law) is T − G + G / 1.50. For Beam, G is 22.536 s of 31.797 s. At 1.25× on those calls, the same model gives 27.289 s. At 1.50× it gives 24.285 s. The split CSV includes both alternatives. We have no calibration on this card or evidence that these calls saturate memory bandwidth.

## All 30 completed comparisons

| Model | Stock CPU | CPU trial6 | RTX 3070 | RTX 5070 estimate* |
|---|---:|---:|---:|---:|
| Flange † | 60.760 | 65.374 | **24.425** | 19.512 |
| Beam | 64.405 | 64.793 | **31.797** | 24.285 |
| Cantilever 28 | 11.262 | 8.811 | **2.600** | 2.460 |
| Cantilever 22 | 3.926 | 3.333 | **1.601** | 1.542 |
| Plate | 1.887 | 1.996 | **1.431** | 1.360 |
| Flexure | 2.885 | 3.005 | **1.556** | 1.492 |
| hueeber1_mortar | 3.860 | **3.052** | 3.604 | 3.572 |
| hueeber1_mortar (extra output) † | 3.625 | **3.125** | 3.480 | 3.450 |
| bolt | 0.628 | **0.554** | 1.502 | 1.488 |
| coupling13 | **0.200** | 0.207 | 0.773 | 0.765 |
| beamnh † | 0.250 | **0.235** | 0.872 | 0.863 |
| beamog | 0.248 | **0.237** | 0.872 | 0.863 |
| beampkin † | 0.382 | **0.341** | 1.070 | 1.059 |
| beam20t † | **0.179** | 0.188 | 0.744 | 0.736 |
| beamptied1 | **0.175** | 0.189 | 0.762 | 0.754 |
| beammpc | 0.277 | **0.234** | 0.915 | 0.904 |
| beamrb | 0.255 | **0.231** | 0.900 | 0.890 |
| friction1 | **0.275** | 0.460 | 1.017 | 1.009 |
| friction1 (extra output) ‡ | 0.273 | **0.215** | 1.004 | 0.995 |
| friction_f2f | 0.259 | **0.213** | 0.932 | 0.923 |
| pret1 | **0.165** | 0.167 | 0.761 | 0.759 |
| solidshell2 | 0.249 | **0.206** | 0.899 | 0.888 |
| achtel29 | 0.845 | **0.173** | 0.726 | 0.718 |
| beam10p | **0.160** | 0.172 | 0.748 | 0.740 |
| anipla2 † | 0.175 | **0.051** | 0.779 | 0.771 |
| slide_pattern | 0.530 | **0.130** | 1.818 | 1.808 |
| slide_pattern (extra output) | 0.526 | **0.087** | 1.722 | 1.709 |
| changefric | 10.041 | **0.330** | 27.447 | 27.252 |
| linear | 0.140 | **0.051** | 3.085 | 3.072 |
| nlgeom | 0.182 | **0.053** | 0.912 | 0.900 |

- Single recorded runs from different sessions. The GPU timings come from the earlier 3070-specific F build that underlies this port. The CPU column uses trial6. The table does not benchmark the new dispatcher or establish a universal crossover size.
- The 3070 was forced in 23 cases, including small jobs normally sent to the CPU. In 19 inputs we added SOLVER=PARDISO to the static procedure on all three copies. No convergence limits were relaxed. Some entries differ only in requested outputs. The first GPU launch for linear includes startup overhead. For changefric an initial 12-second timeout was excluded and the completed retry is shown.
- Total wall times include startup and output. A residual or iteration check is insufficient by itself. We compared available FRD/DAT values in all three pairs, STA rows and the first five CVG columns. Some residual columns differed. Output-group tolerance was the larger of 1e−5 of the reference peak and 1e−10, with a 1e−8 floor for FORC and ERROR. Pointwise tolerance was the larger of 1e−5 of the absolute reference value and 1e−8.
- 23 inputs met both output checks. † Six met the group check with pointwise differences. ‡ For friction1 (extra output), mixed precision exceeded the group tolerance for displacement, stress and ERROR. A forced FP64 rerun took 0.997 s and passed both checks. Treat that mixed-precision row as diagnostic. Five of six small FP64 retests passed both checks. The mortar case with extra output retained three individual differences. Check your own quantities before relying on a result.

## Separate partial contact example

| Stage | Stock CPU | CPU trial6 | RTX 3070 hybrid |
|---|---:|---:|---:|
| Preparation (estimate) | 12.960 | 13.694 | 3.447 |
| Remaining work (estimate) | 402.038 | 153.420 | 141.263 |
| Through iteration 5 | 414.998 | 167.114 | 144.711 |

First increment only. Intentionally stopped after the fifth iteration, with a separate hybrid test build. At iteration two the GPU trace had two fewer contact elements. No final state or 5070 estimate is claimed. This example is excluded from the 30 runs. The input is private.
