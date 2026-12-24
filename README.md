# CalculiX 2.24 · Reusing PARDISO analysis and solving on a Tesla V100

This branch contains two independent experiments for static solid analysis. The CPU path keeps the PARDISO symbolic plan across compatible Newton systems. The GPU path uses cuDSS for sparse FP64 factorization and solution. Both check the current equations. The question for upstream review is whether a small, separately tested PARDISO lifetime change would be useful.

[Source changes and review map](changes/README.md) · [Build and reproduce](BUILD.md) · [Results and accuracy](results/README.md) · [Five input decks](models) · [Method](METHOD.md)

## Findings

Seconds are medians of two complete solver runs. Speedups are medians of the two paired stock-to-candidate ratios. The reference is unmodified CalculiX 2.24 compiled with oneMKL PARDISO. All cases used the same Windows host with a 16-thread request. Timing includes I/O, assembly, linear solves, retries and internal checks. Meshing is excluded.

| Case | Stock s | CPU s | CPU speed | V100 s | V100 speed |
|---|---:|---:|---:|---:|---:|
| Flexure | 3.148 | 1.547 | 2.03× | 1.777 | 1.86× |
| Plate | 2.025 | 0.637 | 3.18× | 1.046 | 1.94× |
| Flange | 58.702 | 22.494 | 2.61× | 11.757 | 5.03× |
| Beam | 88.289 | 107.445 | 0.82× | 11.363 | 7.77× |
| Contact | 286.810 | 251.035 | 1.14× | 26.794 | 10.70× |

The CPU benefit depended on the model. The elastic Plate and Flange cases used a single-precision factor with double-precision refinement. On Beam this attempt failed its accuracy guard and a full double-precision solve followed. Both attempts count toward the recorded time. The Contact and Flexure cases exercised repeat analysis. The V100 also ran eligible tetrahedral element kernels. The host still ran the outer iteration and contact integration.

All 20 comparisons to the reference passed at output precision. Across both alternatives and both rounds, the largest absolute component differences divided by the reference field peak were 2.93e-07 for displacement and 6.85e-07 for stress. All 15 within-build repeat checks passed. Individual times and the contact convergence history are included in the [measurements](results/README.md).

## Review or reproduce

1. Inspect the [CPU patch](changes/ccx-2.24-cpu.patch) alongside [the repeat policy](source/cpu/source/repeated.inc). Inspect the [V100 patch](changes/ccx-2.24-v100.patch) alongside [the cuDSS calls](source/gpu/direct/fast_session.h). The [CPU](source/cpu) and [V100](source/gpu) folders contain added sources. The original 2.24 archive is obtained separately.
2. To inspect the recorded measurements with Python 3.11+ and no solver dependencies, run `python -B tools/check_records.py` in a checkout. This checks file hashes and recomputes the summary using the saved records. Raw process logs and large FRD outputs are regenerated locally.
3. For independent testing, follow the [Windows build procedure](BUILD.md) and compare freshly generated results with [the field validator](tools/verify.py). Start with [Flexure](models/Flexure.inp). A [separate control](results/symbolic.json) changes the CPU repeat policy on the same build. The [PrePoMax 3.0.0 integration check](results/prepomax) also covers STEP import, meshing, job submission and result readback.

This is a review branch for the [CalculiX contribution process](https://github.com/Dhondtguido/CalculiX/blob/master/CONTRIBUTE). It is limited to the tested cases and platform. Independent replication, the full upstream suite and maintainer review remain open. No upstream endorsement is implied.

**AI use.** OpenAI Codex, including GPT-6.3 Astra workers, materially assisted the port, comparison against 2.24, test and build scripts, benchmark execution, analysis and drafting. Validation used real workstation runs, cross-build and cross-round numerical comparisons, analytic checks and source reconstruction. No independent human code audit is claimed.

**Licensing.** See [LICENSE.md](LICENSE.md). Added software is GPL-2.0-only. Original benchmark models and documentation are CC BY 4.0. Upstream notices and component-specific terms are preserved.

