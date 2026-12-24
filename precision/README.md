# CPU precision preview for CalculiX 2.24

[Quick start and ZIP](../README.md) · [Per-model table](summary.csv) · [57 individual comparisons](trials.csv) · [Input and result hashes](output_hashes.json) · [Decision code](../source/cpu/source/precision.inc)

## Use a separate copy

1. On Windows x64 extract the ZIP, for example under `D:\ccx`. Use a short local path where you can create a sibling directory. Keep the kit outside the application. Review the [terms](../LICENSE.md) and the [launcher](../Try_CPU_224.cmd).
2. Prepare a clean PrePoMax 3.0.0 directory with its default settings. Install [Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/visual-cpp-build-tools/) with Desktop development with C++, MSVC x64 and a Windows SDK. A graphics card is unnecessary. Leave at least 4 GiB free for setup and extra space for large results.
3. Double-click **Try_CPU_224.cmd** and choose the directory containing PrePoMax.exe. You can also drag that directory onto the command file. The script checks the selector, copies the application and verifies the required files. It fetches a private Python 3.14.10 runtime from python.org, the [official 2.24 tarball](https://www.dhondt.de/ccx_2.24.src.tar.bz2) and [26 MSYS2 packages](../source/gpu/msys2-packages.sha256). It verifies SHA-256 before use. The first run needs internet access or a populated cache. No system Python, administrator rights for the trial or global PATH edits are required.
4. Wait for **PASS** and the printed work folder. In that new folder open `demo\report.txt`. `demo\pairs.json` contains field errors and timings. Inspect `solver.log` within each run for `PRECISION_PRECHECK` and `CPU_PARDISO VERIFIED`. The small trial runs LongTaper, ShortTaper and Axial twice each. Expected choices on the measurement host were direct FP64, mixed precision and the original policy, respectively. Low memory can suppress the precheck.
5. Use **Start_CPU_224_Precision.cmd** in the work folder for the private application copy. Try an input from `demo\inputs`. Check that the job log identifies CalculiX 2.24 and the CPU solver. Back up your models and validate important work against a reference solver. Use the original shortcut to return to your original setup.
6. For the two larger bends, double-click **Repeat_Benchmark.cmd**. Its new `repeat-…` directory contains reports, solver logs and raw outputs. Each mode runs three times with the first mode alternating by pair. Avoid other heavy workloads. A quick trial checks functionality. It cannot establish a reliable speedup.

**Setup issues.** Keep the full folder structure together. Use a clean settings file and the specified release, not an existing patched copy. If automatic Visual Studio detection fails, use a VS 2022 x64 Native Tools prompt. If the network is restricted, the cache defaults to `%LOCALAPPDATA%\CCX224-Preview\cache`. It holds downloaded archives. The script stops on missing or mismatched components. [Report the first error and tool versions](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/issues/new) after redacting personal paths. Never post private models, full logs or the locally compiled program.

For unattended setup, set `CCX224_BATCH=1`, `CCX224_APP` to the original folder and optionally `CCX224_OUT` to a **new** short path and `CCX224_CACHE` to a local cache. Run `Try_CPU_224.cmd`. No earlier run is overwritten. The generated copies and cache can be removed when no longer needed, after saving your own work.

## What the CPU code does

- The original CPU experiment splits PARDISO analysis (phase 11) from numerical factorization (22) and solving (33). Only a compatible symbolic plan can be retained when values change.
- This update targets a different expense. Some eligible elastic solves try single-precision factors and up to 15 double-precision residual corrections, then need a complete FP64 retry. The selector estimates whether to go straight to FP64. It does not reuse old numerical factors.
- The [linstatic.c change](../changes/ccx-2.24-cpu.patch) provides a temporary view of the current coordinates, degrees of freedom and right-hand side. [guard.c](../source/cpu/source/guard.c) checks eligibility before [precision.inc](../source/cpu/source/precision.inc) projects the current symmetric stiffness matrix onto two bending shapes built from the clamped plane. A normalized projected Ritz value at most 2⁻²⁰ and projected amplification at least 2²¹ trigger direct double precision. These are empirical thresholds. The diagnostic supplies no solution.
- The tested path requires an eligible linear static system, one right-hand side, at least 30,000 equations, the automatic memory policy with a solver budget above 8 GiB and additional headroom. The projection expects a planar, fully fixed support and sufficient bending load. It allocates 16 bytes per equation up to 128 MiB and releases them before factorization. Ambiguous maps, partial constraints, poor projection or insufficient memory leave the existing policy in place. Nonlinear contact is outside this selector.
- `CCX_CPU_PRECISION=auto` enables selection. `fixed` disables the precheck on the same CPU build. The solver retains the current-system residual test and FP64 retry. No nonlinear convergence criterion was relaxed. A launcher update also admits matched element pressure records on eligible inputs.

## Measurements

Windows x64, Ryzen 9 3950X, 64 GiB RAM, 16 requested threads. Solver startup through exit, including result writing and retries. No meshing, GUI time or external validation. All comparisons below use this CPU build with the precheck off and on. Unmodified 2.24 with PARDISO supplied the numerical reference. The saved three-way CPU and V100 timings in [results](../results) belong to the parent commit.

| Case | Runs per mode | Fixed, s | Auto, s | Change in time | FP64 retries |
|---|---:|---:|---:|---:|---:|
| LongBend | 3 | 2.450 | 1.805 | −26.31% | 3 → 0 |
| WideBend | 3 | 3.160 | 2.233 | −29.36% | 3 → 0 |
| Beam | 2 | 41.948 | 44.262 | +5.52% | 0 → 0 |
| Ten additional shapes, summed | 1 per shape | 7.103 | 6.428 | −9.50% | 6 → 1 |

The first three rows use medians. Beam needed 14 corrections in both modes. Its slower first auto trial included roughly 5.34 s outside the solver's internal timer. The cause is unknown and the full time is included. Only six of the ten additional shapes improved. TetStub took 0.541 s versus 0.410 s in a single pair. The selector missed retries on Hollow and Rod120. Rows marked `regression only` in trials.csv ran with other activity and are unsuitable for timing comparisons. `select` means auto. An excluded decision in a fixed run means no precheck was requested.

**Numerical checks.** Across 34 distinct models, 39 auto and 18 fixed runs passed comparisons with stock output. Earlier reference files were reused after hash checks for existing cases. The ten extra shapes received fresh references. For auto, max |candidate − reference| divided by the corresponding reference field peak was 0.0008139611% for exported displacement and 0.0004020311% for stress. The field tolerance was the larger of 0.001% of the peak and an absolute floor (1e−10 for displacement and stress, 1e−8 for nodal force and the error indicator). The largest reported linear backward error was 2.456e−16 or less. Increment and iteration histories were checked. These measures describe numerical agreement at output precision. They cannot establish physical accuracy for other models.

**Rebuild test on the same host.** A separate build from this source layout used the pinned cached tools. [Three smoke pairs](quick_pairs.json) passed. [Three fresh pairs per larger case](rebuild_pairs.json) gave median 2.473 → 1.756 s for LongBend and 3.341 → 2.288 s for WideBend. These are additional checks, separate from the table. The [PrePoMax API check](prepomax_check.json) read back 2,117 nodes and 320 C3D20 elements. The axial displacement was −0.040 mm and peak von Mises stress 42.002 MPa versus analytical −0.040 mm and 42 MPa. This small integration example checks application wiring. The larger bends exercise the selector.

## Reproduce or inspect

In the extracted kit with Python 3.11+, use `python -B precision/check.py` to check the saved measurements and `python -B precision/make_inputs.py NEW_FOLDER` to regenerate the 29 extra decks. The [other five inputs](../models) are included. See [the manual build](../BUILD.md) for independent stock compilation and full field validation. Binary hashes may differ with build paths and compiler versions.

In a completed work folder, for example, use the local Python runtime to test more shapes.

```bat
py\python.exe -I -B src\precision\compare.py --exe PrePoMax\SolverCPU\CCX_CPU.exe --out more --models TetTaper Hollow ExtraSupport --repeats 3
```

The quick tool compares paired CPU displacement, stress, nodal force, reaction, STA and CVG outputs and checks each reported backward error. It does not run stock. The [57 comparison records](trials.csv) use separate stock runs. The [offline viewer](../Open_results.html) replays the last threshold only, using the last saved projection per model. It does not estimate new timings. All software here is experimental. OpenAI Codex assisted the code, numerical checks and documentation. Independent validation on other machines remains open.
