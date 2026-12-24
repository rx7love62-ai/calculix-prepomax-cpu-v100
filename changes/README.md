# Developer review map

Start with the PARDISO lifetime across successive Newton iterations. This is a discussion prototype. A useful upstream change could be much smaller than these two Windows builds. The patches are alternative deltas relative to the same [official 2.24 archive](https://www.dhondt.de/ccx_2.24.src.tar.bz2). [Build and reproduce](../BUILD.md) from the branch root.

## CPU

**New in this branch.** [Pre-factorization decision](../source/cpu/source/precision.inc) and [paired tests](../precision/README.md). The new hunk in linstatic.c passes a temporary read-only view into the solver and clears it after the call. The numerical solve must still pass its normal residual checks. The 15-step cap applies only to the eligible mixed path.

- [Upstream delta](ccx-2.24-cpu.patch) and [file-by-file inventory](../source/cpu/CALCULIX-CHANGES.md). In the unmodified 2.24 `pardiso.c` main path, `pardiso_factor` requests phase 12, `pardiso_solve` requests 33 and cleanup releases the handle. Phase 12 combines ordering and symbolic analysis with numerical factorization.
- [Repeat logic](../source/cpu/source/repeated.inc). Read `repeat_eligible`, `repeat_same` and `known_structure`. This implementation separates **where entries and fill will be stored** from **the factors computed from current values**. The reuse key checks dimensions, matrix type, index base, nonzero count, thread and solver configuration and all CSR row offsets and column indices. Eligibility also depends on the number of right-hand sides, problem size, available memory and solver mode. Row magnitudes and diagonal signs have additional guards because matching and scaling can depend on values.
- A fresh symbolic plan uses phase 11. A changed matrix on the repeated direct path takes phase 22 (numeric factorization) and 33 (solve). Phase 0 can release numeric storage while keeping analysis state. Reject a changed pattern or incompatible controls and start a new plan. The current linear system must pass a residual check. Retaining an old factor without checking changed values would not solve this problem. See [oneMKL PARDISO phases](https://www.intel.com/content/www/us/en/docs/onemkl/developer-reference-c/2026-0/pardiso.html).
- [Other acceleration and guards](../source/cpu/source/guard.c) include memory checks and independent verification. [Selected elastic problems](../source/cpu/source/mixed.inc) first try a single-precision factorization and double-precision correction. The double-precision retry can make the combined run slower. Element assembly, CSR conversion, input and FRD output also differ. No single-step speedup can be attributed to repeated symbolic reuse within a single solve.
- For a focused test, [toggle repeat policy](../tools/symbolic.py) on Flexure and inspect actual phase counts. This switch controls eligibility for more than one cache. Measure phase 11 separately before making a narrower upstream claim. A candidate follow-up would leave dispatch, precision, assembly and I/O unmodified, test invalidation on changing contact and preserve the existing solver API.

## Tesla V100

- [Upstream delta](ccx-2.24-v100.patch) and [file-by-file inventory](../source/gpu/CHANGES.md). Follow the adapter in [ccxgpu.cpp](../source/gpu/direct/ccxgpu.cpp) and the direct path in [fast_session.h](../source/gpu/direct/fast_session.h). The V100 path uses the [cuDSS API](https://docs.nvidia.com/cuda/cudss/functions.html) for analysis, sparse FP64 numerical factorization and forward/back substitution. Analysis can be retained when the full pattern matches. A different pattern triggers new analysis. GPU residual evaluation and componentwise verification are separate from the cuDSS call.
- [Capacity policy](../source/gpu/direct/capacity_policy.h), buffer management and [CUDA assembly sources](../source/gpu/assembly) implement additional optimizations. Host and device share the workflow. Host code still drives the step and convergence loop. A device selection message alone establishes no work. Inspect per-solve events, verification counts, and the number of GPU element and result records actually consumed. A zero count means no demonstrated offload for that stage.
- This experiment is independent of the [solver plugin discussion by octavianS](https://calculix.discourse.group/t/4406). No claim of priority or comparison with that implementation is made. Separating a solver-only interface from assembly changes would simplify review.

## What was kept from 2.24

The port keeps the 2.24 input, interface-load, material and contact argument changes. The upstream removal of redundant projection work in `treatmasterface.f` made an older change unnecessary. The CPU build retains upstream versions of `objective_shapeener_dx.f` and `resultsmech_se.f`. The V100 build removes duplicate copies of 15 helpers. Unchanged [upstream improvements](https://www.dhondt.de/new_calc.htm), including changes to geometrically nonlinear material calculations, are shared by the reference.

## Optional changes outside timing

[Element pressure](element-pressure.patch) is shown as a historical diff. This branch includes it in the launcher. Do not apply it again. The [out-of-core experiment](OOC.md) was tested separately in the parent branch and is outside this trial.

## Provenance

Independent changes by rx7love62-ai, ported on 2026-12-24 with OpenAI Codex including GPT-6.3 Astra workers. AI assisted implementation, source comparison, test orchestration, numerical checks, analysis and writing. The maintainer discussion concerns a reproducible experiment rather than a request to merge the full branch. See [license and attribution](../LICENSE.md). The individual upstream implementations remain in the separately acquired archive. The [restoration manifest](restore.json) records exactly which files are required.

