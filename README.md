# CalculiX analysis up to 3.91× faster on CPU and 11.46× faster on V100!

**Five models excluding the regular grid.** The CPU maximum comes from a ribbed flange. The Tesla V100 maximum comes from changing contact. Elapsed time covers solver process launch through exit, including assembly, calculation, validation by the solver and output. Meshing and GUI operations are excluded.

**Distribution update · 20 December 2026**

The full source and model package and its checksum have been withdrawn while we review redistribution rights for three upstream routines and two pipe models. Please do not redistribute that package. The timings and validation results are unchanged.

The two pipe tests used the [PVC Tee 32mm model by Javier Castellanos (Mirddyn)](https://github.com/FreeCAD/FreeCAD-library/commit/13d7ff5be0d68af9acbdd6ab93b6c0ab223f6bb6). See the [corrected credit and adaptation details](LICENSE.md#pipe-model-credit).

[Read the four-page report](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/download/v1.0.0/Report.pdf) · [Release notice](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/tag/v1.0.0) · [Verify the PDF](SHA256SUMS.txt)

This independent Windows project compares two external CalculiX 2.22 solver extensions with the original PARDISO executable shipped in PrePoMax 3.0.0. The GUI and mesher remain unchanged. GitHub's automatic source archives contain review materials only. The [release notice](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/tag/v1.0.0) corrects the original v1.0.0 snapshot.

| Model | Original | CPU | V100 | CPU speedup | V100 speedup |
|---|---:|---:|---:|---:|---:|
| Ribbed flange, C3D8 |75.43 s|19.31 s|10.53 s|**3.91×**|7.16×|
| Curved beam with slots, C3D8 |117.41 s|79.69 s|10.34 s|1.47×|11.36×|
| Pipe tee, C3D10 |62.53 s|18.65 s|12.12 s|3.35×|5.16×|
| Geometrically nonlinear tee |14.35 s|6.23 s|4.22 s|2.30×|3.40×|
| Opening contact |286.16 s|187.56 s|24.98 s|1.53×|**11.46×**|

Ratios use the original unrounded times. One run per condition on a shared Windows workstation with a Ryzen 9 3950X, 64 GiB RAM, 16 threads requested, automatic thread profiles and a Tesla V100-SXM2 16 GB. Some background work overlapped. On a separate rebuild the V100 contact run took 28.15 s. [Rebuild observations](results/Reproduction.md) · [Measurements](results/measurements.csv) · [Numerical checks](results/validation.csv)

## What to review first

* **Sparse layout.** In the original CalculiX 2.22 source, start with `src/pardiso.c::pardiso_factor` and the reduction in `src/mafillsmmain.c`. Reuse index mappings and symbolic analysis only after checking the sparse pattern. For the nonlinear tee, symbolic analyses fell from three to one. All three numerical factorizations were retained. For contact the pattern changed at solve ten. Both extensions logged two analyses and thirteen numerical factorizations.
* **CPU selection.** Double-precision residual checks rejected the first mixed-precision attempt on the beam. Its retry is included. Bypassing this attempt took 51.09 s.
* **GPU work.** Transfer changed coefficients while retaining a compatible structure. On the nonlinear tee the instrumented index transfers fell from 185.56 to 61.85 MB. Eligible tetrahedral stiffness and results can also be processed on the device.
* **Special case.** The sixth deck is a uniform Cartesian block with repeated stiffness and probe output. It uses a dedicated method. It is excluded from the headline and the table above.

[File index](changes/files.csv) · [CPU source diff](changes/ccx-2.22-cpu.patch) · [V100 source diff](changes/ccx-2.22-v100.patch). These review diffs cover edits to original files. They omit the added files needed for a complete build. The test decks are currently unavailable.

## Test environment

The tests used an unmodified PrePoMax 3.0.0 installation on Windows x64, Python with NumPy, Visual Studio C++ tools and MSYS2 UCRT64. The GPU runs used a Tesla V100, CUDA 12.9 Update 1, VS 2022 Build Tools and cuDSS 1.0.0.35 for CUDA 12. No linked binaries are distributed.

All 12 ordinary comparisons and three switch-off tests passed the specified checks of printed fields and histories. The near-zero error estimate on the uniform block required the absolute tolerance. This is a small benchmark set. Please check your own accuracy requirements and repeat timings independently.

[Licensing and model credits](LICENSE.md). Development, tests and documentation used AI assistance. All reported times are local solver measurements. No official endorsement is implied.