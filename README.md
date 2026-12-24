# CalculiX performance experiments for PrePoMax

## New · CalculiX 2.24 CPU preview

[**Download the 2.24 source and quick trial (ZIP)**](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/archive/refs/heads/ccx-2.24-precision.zip) · [Instructions and results](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/tree/9f0efd3d89c61af71c6fa18c008a184f0b1b3c2a) · [Check PrePoMax with a beam](PrePoMax-2.24-check.md) · [Changes since the first 2.24 experiment](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/compare/d799588fb91ca86a99630342a288d9b65133cd4f...9f0efd3d89c61af71c6fa18c008a184f0b1b3c2a)

The CPU solver can now skip an expensive mixed-precision attempt on selected bending problems. Median solver time fell by 26% on LongBend and 29% on WideBend, while Beam took 5.5% longer. The comparison toggles the precheck in the same CPU build. [57 numerical comparisons on 34 models](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/tree/9f0efd3d89c61af71c6fa18c008a184f0b1b3c2a/precision) used stock CalculiX 2.24 with PARDISO as the accuracy reference.

1. Extract the ZIP. **Open_results.html** lets you explore the saved runs offline in a browser.
2. To run real solves on Windows x64, review the scripts, then double-click **Try_CPU_224.cmd** and select a clean PrePoMax 3.0.0 folder. This needs VS 2022 C++ tools, a Windows SDK, internet on first use and at least 4 GiB free disk. The script builds a private copy and compares three cases automatically.
3. After PASS, open **Start_CPU_224_Precision.cmd** in the new work folder. Use **Repeat_Benchmark.cmd** to measure the two larger bending cases.

The earlier [2.24 CPU and Tesla V100 study](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/tree/d799588fb91ca86a99630342a288d9b65133cd4f) remains available. The new quick trial is CPU-only. **The v1.2.0 installer below targets CalculiX 2.22.**

---

## CalculiX 2.22 · Analysis up to 3.91× faster on CPU and up to 11.46× faster on V100!

[**Download PrePoMax_HighSpeed_Patch.exe for Windows x64**](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/download/v1.2.0/PrePoMax_HighSpeed_Patch.exe) · [Setup guide](installer/README.md) · [Release and checksums](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/tag/v1.2.0) · [Installer tests](installer/validation.md)

> **Couldn't install the patch? [Please report the problem here](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/issues/new?template=installation-problem.yml).**
>
> I'd really appreciate a short report, even if you only know where setup stopped. It helps me make installation easier for everyone. GitHub reports are public. Please remove personal details and file paths, and keep your models and full logs private.

**New in v1.2.0** — Double-click the installer, select a clean PrePoMax 3.0.0 folder, review the prerequisites, allow downloads and choose **Apply patch and test**. It detects CPU, memory and GPU, builds the solvers in a separate workspace and checks a nonlinear model against stock PARDISO. Use **Launch CPU**, **Launch V100** or **Run benchmark** after the test passes. The original application and mesher stay unchanged.

The unsigned installer requires Internet access, .NET Framework 4.8, VS 2022 C++ tools and a Windows SDK. It offers Microsoft setup with separate consent if the compiler is missing. GPU mode requires a Tesla V100 and a compatible driver. The first local build can take several minutes. See the [guide](installer/README.md) for free space, package downloads and tested configurations.

## Original solver benchmarks

[**Get the v1.1.0 patch kit and six test inputs**](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/tag/v1.1.0) · [Checksums](SHA256SUMS.txt) · [License and model credits](LICENSE.md)

The largest speedups in the original five non-grid tests came from different models. The CPU extension cut solver time for a ribbed flange from 75.43 s to 19.31 s. The Tesla V100 extension cut opening contact from 286.16 s to 24.98 s. Both models are included in this release. Times cover solver launch through exit, including assembly and output. Meshing and the GUI are excluded.

## Manual build with the v1.1.0 patch kit

1. Download `CalculiX-2.22_PrePoMax-3.0.0_CPU-V100_patches_v1.1.0.zip` from [Releases](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/tag/v1.1.0) and verify its SHA-256. For a manual solver build, use the named kit asset. The automatic repository archives omit the full build kit.
2. Obtain [the original CalculiX 2.22 source archive](https://www.dhondt.de/ccx_2.22.src.tar.bz2) separately. Its SHA-256 is `3a94dcc775a31f570229734b341d6b06301ebdc759863df901c8b9bf1854c0bc`. Check the terms for your intended use.
3. Open `Setup.html` in the extracted kit. Run `tools/integrity.py` and follow the instructions for `restore_sources.py` before building. The script uses Python’s standard library and checks both reconstructed source trees offline. Use separate, new directories. Start with `Flexure.inp`.
4. Open `Report.html` for the new and retained measurements, `Developer.html` for upstream entry points, and `Review.html` for 40 CPU and 34 V100 file changes.

The package provides source patches, added modules, scripts and six original input decks. It excludes full upstream source trees, both previous pipe decks, the stock application, SDKs and compiled solvers. Keep reconstructed source trees and linked applications private pending a separate rights review.

## Tests included in v1.1.0

This independent Windows project compares external solvers against the original PARDISO executable shipped with PrePoMax 3.0.0. The GUI and mesher remain unchanged.

| Model | Original | CPU | V100 | CPU speedup | V100 speedup |
|---|---:|---:|---:|---:|---:|
| Ribbed flange, C3D8 |75.43 s|19.31 s|10.53 s|**3.91×**|7.16×|
| Curved beam with slots, C3D8 |117.41 s|79.69 s|10.34 s|1.47×|11.36×|
| Opening contact |286.16 s|187.56 s|24.98 s|1.53×|**11.46×**|
| Plate with a square opening, C3D10 |2.485 s|1.475 s|1.772 s|1.69×|1.40×|
| Nonlinear cantilever, C3D10 |3.333 s|1.625 s|1.577 s|2.05×|2.11×|

The first three rows retain the original measurements on unchanged inputs. The sixth input, a uniform block with a dedicated solver, is excluded from the headline and table. The last two rows are new single runs on separately generated models after rebuilding both solvers. They replace the pipe models in the kit. All four new comparisons and two reuse controls passed the specified output and history checks. A preliminary cantilever run with an earlier build took 4.547 s on V100 and 3.876 s on the stock solver. Short runs vary considerably.

[New timing rows](results/new/measurements.csv) · [30 numerical checks](results/new/validation.csv) · [Original four-page report](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/download/v1.0.0/Report.pdf)

Ratios use the original unrounded times. One run per condition on a shared Windows workstation with a Ryzen 9 3950X, 64 GiB RAM, 16 threads requested, automatic thread profiles and a Tesla V100-SXM2 16 GB. Some background work overlapped. On a separate rebuild the V100 contact run took 28.15 s. [Rebuild observations](results/Reproduction.md) · [Measurements](results/measurements.csv) · [Numerical checks](results/validation.csv)

## What to review first

* **Sparse layout.** In the original CalculiX 2.22 source, start with `src/pardiso.c::pardiso_factor` and the reduction in `src/mafillsmmain.c`. Reuse index mappings and symbolic analysis only after checking the sparse pattern. For the nonlinear tee, symbolic analyses fell from three to one. All three numerical factorizations were retained. For contact the pattern changed at solve ten. Both extensions logged two analyses and thirteen numerical factorizations.
* **CPU selection.** Double-precision residual checks rejected the first mixed-precision attempt on the beam. Its retry is included. Bypassing this attempt took 51.09 s.
* **GPU work.** Transfer changed coefficients while retaining a compatible structure. On the nonlinear tee the instrumented index transfers fell from 185.56 to 61.85 MB. Eligible tetrahedral stiffness and results can also be processed on the device.
* **Special case.** The sixth deck is a uniform Cartesian block with repeated stiffness and probe output. It uses a dedicated method. It is excluded from the headline and the table above.

[File index](changes/files.csv) · [CPU source diff](changes/ccx-2.22-cpu.patch) · [V100 source diff](changes/ccx-2.22-v100.patch). These review diffs cover edits to original files. The additional modules and build scripts are in the v1.1.0 patch kit.

## Test environment

The tests used an unmodified PrePoMax 3.0.0 installation on Windows x64, Python with NumPy, Visual Studio C++ tools and MSYS2 UCRT64. The GPU runs used a Tesla V100, CUDA 12.9 Update 1, VS 2022 Build Tools and cuDSS 1.0.0.35 for CUDA 12. Compiled solver binaries are excluded from both releases.

In the original release, all 12 ordinary comparisons and three switch-off tests passed the specified checks of printed fields and histories. The near-zero error estimate on the uniform block required the absolute tolerance. This is a small benchmark set. Please check your own accuracy requirements and repeat timings independently.

The [original v1.0.0 kit was withdrawn](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/tag/v1.0.0). The [corrected historical model credit](LICENSE.md#pipe-model-credit) applies to the earlier measurements. Development, tests and documentation used AI assistance. All reported times are local solver measurements. No official endorsement is implied.
