> **Earlier 2.24 experiment.** These CPU and V100 results belong to the [parent revision](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/tree/d799588fb91ca86a99630342a288d9b65133cd4f). See [new CPU measurements](../precision/README.md) for this branch.

# Measurements on CalculiX 2.24

Two fresh runs per implementation and case, with the order reversed on the second round. The reference is unmodified 2.24 built with oneMKL PARDISO. The two branches include changes beyond the linear solver. All times are seconds on the same Windows workstation with a 16-thread request and one Tesla V100-SXM2-16GB. Read the [protocol](../METHOD.md) and [reproduction instructions](../BUILD.md).

## Wall time from process start to exit

| Model | Stock R1 / R2 | CPU R1 / R2 | CPU speed R1 / R2 | V100 R1 / R2 | V100 speed R1 / R2 |
|---|---:|---:|---:|---:|---:|
| Flexure | 3.072 / 3.224 | 1.526 / 1.567 | 2.01× / 2.06× | 2.143 / 1.410 | 1.43× / 2.29× |
| Plate | 2.002 / 2.048 | 0.635 / 0.639 | 3.15× / 3.21× | 1.056 / 1.035 | 1.90× / 1.98× |
| Flange | 51.571 / 65.834 | 20.049 / 24.940 | 2.57× / 2.64× | 12.326 / 11.187 | 4.18× / 5.88× |
| Beam | 80.250 / 96.328 | 102.344 / 112.545 | 0.78× / 0.86× | 11.334 / 11.393 | 7.08× / 8.46× |
| Contact | 289.072 / 284.548 | 252.750 / 249.321 | 1.14× / 1.14× | 26.851 / 26.736 | 10.77× / 10.64× |

Median time and median paired speedup are computed separately. An entry below 1× is a slowdown. See [summary.csv](summary.csv) for min/max ratios and time spread.

| Model | Stock s | CPU s | CPU speed | V100 s | V100 speed |
|---|---:|---:|---:|---:|---:|
| Flexure | 3.148 | 1.547 | 2.03× | 1.777 | 1.86× |
| Plate | 2.025 | 0.637 | 3.18× | 1.046 | 1.94× |
| Flange | 58.702 | 22.494 | 2.61× | 11.757 | 5.03× |
| Beam | 88.289 | 107.445 | 0.82× | 11.363 | 7.77× |
| Contact | 286.810 | 251.035 | 1.14× | 26.794 | 10.70× |

## What ran

The repeat policy used **one symbolic analysis and three numerical factorizations** for Flexure. Contact needed **two analyses for thirteen numerical factorizations**. The first plan was invalidated at the start of the second increment. The V100 used the same analysis counts. Plate and Flange accepted the CPU mixed-precision correction. Beam attempted it, reached the refinement guard and then paid for a full double-precision solve. This cost is included in both runs.

| Model | Mode | Phase 11 / 22 / 33 or cuDSS analysis / factor / verified solves, R1 & R2 | Analysis hits, R1 & R2 | Mixed attempts / retries, R1 & R2 |
|---|---|---|---|---|
| Flexure | cpu | 1/3/3 & 1/3/3 | 2 & 2 | 0/0 & 0/0 |
| Flexure | v100 | 1/3/3 & 1/3/3 | 2 & 2 | — |
| Plate | cpu | 1/1/6 & 1/1/6 | 0 & 0 | 1/0 & 1/0 |
| Plate | v100 | 1/1/1 & 1/1/1 | 0 & 0 | — |
| Flange | cpu | 1/1/5 & 1/1/5 | 0 & 0 | 1/0 & 1/0 |
| Flange | v100 | 1/1/1 & 1/1/1 | 0 & 0 | — |
| Beam | cpu | 2/2/13 & 2/2/13 | 0 & 0 | 1/1 & 1/1 |
| Beam | v100 | 1/1/1 & 1/1/1 | 0 & 0 | — |
| Contact | cpu | 2/13/13 & 2/13/13 | 11 & 11 | 0/0 & 0/0 |
| Contact | v100 | 2/13/13 & 2/13/13 | 11 & 11 | — |

See [log counts](path-counts.json) and [GPU events](results.json). CPU counts include the separate mixed-precision factor and correction phases. A retry can make them exceed the number of accepted solutions.

### Additional CPU repeat-policy control

Four additional Flexure runs outside the timed series used the same accelerated CPU build, with the repeat policy disabled, enabled twice and disabled again. The table gives the complete solver time. This control tests the repeat policy as a group. It does not isolate every dependency of the cache.

| Order | Repeat policy | s | Phase 11 | Phase 22 | Phase 33 |
|---:|---|---:|---:|---:|---:|
| 1 | off | 2.309 | 3 | 3 | 3 |
| 2 | on | 1.495 | 1 | 3 | 3 |
| 3 | on | 1.543 | 1 | 3 | 3 |
| 4 | off | 2.346 | 3 | 3 | 3 |

Median wall time fell from 2.328 s to 1.519 s (1.53×). The numerical factorization count stayed at three. [Control records](symbolic.json)

## Accuracy and convergence

All 20 matched comparisons passed, covering 58,495,076 printed scalar comparisons including repetitions. [All 15 cross-round comparisons](repeat.json) passed. These are comparisons at file precision. The table gives the worst absolute difference divided by the corresponding standard field peak across both trials. A fraction of 1e-6 is 0.0001%. Force Δ is the largest absolute difference of printed CVG force residual percentages in percentage points. A dash denotes a missing monitor in a linear step.

| Model | Mode | Iterations | ΔU / peak | ΔS / peak | Force Δ (pp) | Largest linear backward error | Largest componentwise error |
|---|---|---:|---:|---:|---:|---:|---:|
| Flexure | cpu | 3 | 5e-12 | 1.1e-10 | 0 | 1.43e-16 | — |
| Flexure | v100 | 3 | 5e-12 | 1.1e-10 | 0 | 2.05e-16 | 7.58e-16 |
| Plate | cpu | 1 | 4e-09 | 2.01e-11 | — | 1.66e-16 | — |
| Plate | v100 | 1 | 4e-09 | 2.01e-10 | — | 2.25e-16 | 9.82e-16 |
| Flange | cpu | 1 | 1.69e-09 | 5.4e-10 | — | 1.84e-16 | — |
| Flange | v100 | 1 | 1.69e-13 | 5.4e-10 | — | 2.31e-16 | 1.14e-15 |
| Beam | cpu | 1 | 2.93e-07 | 6.85e-07 | — | 1.93e-16 | — |
| Beam | v100 | 1 | 2.93e-07 | 6.85e-07 | — | 5.67e-16 | 1.29e-15 |
| Contact | cpu | 13 | 1.34e-10 | 6.28e-08 | 0 | 1.95e-16 | — |
| Contact | v100 | 13 | 1.34e-10 | 6.28e-07 | 0 | 2.8e-16 | 1.38e-15 |

Step, increment, attempt, Newton iteration and contact counts matched. The force residual and displacement correction columns also matched at printed precision on both nonlinear models. [accuracy.csv](accuracy.csv) includes absolute differences per run. [results.json](results.json) includes the STA and CVG columns, per-field FRD and DAT comparisons, solver checks, hashes and timing data. The percentage monitor in CVG and the linear backward error have different definitions.

The standard timing build does not expose comparable internal linear backward errors. A [separately linked reference observer](reference-residuals.json) gave 8.53e-16 on Flexure, 3.81e-16 on Plate as maximum normwise backward errors. No observer time is used above.

## CPU, RAM and V100 use

Each row shows the median mean-core count and device utilization across the two runs, and the highest measured memory and device peaks. MiB units. CPU and device intervals overlap. Device memory includes the pre-existing baseline. [Per-run data](measurements.csv) and [sampled traces](traces) give the full readings.

| Model | Mode | CPU seconds (median) | Mean cores | Peak commit | Sampled peak RSS | V100 mean / peak % | V100 peak MiB |
|---|---|---:|---:|---:|---:|---:|---:|
| Flexure | stock | 37.11 | 11.79 | 2542.7 | 389.6 | 0.0 / 0 | 151.1 |
| Flexure | cpu | 21.29 | 13.76 | 802.4 | 481.6 | 1.1 / 18 | 151.1 |
| Flexure | v100 | 4.74 | 2.83 | 2928.2 | 786.4 | 19.6 / 65 | 1276.0 |
| Plate | stock | 15.34 | 7.57 | 2658.3 | 487.7 | 0.0 / 0 | 151.1 |
| Plate | cpu | 7.23 | 11.35 | 665.8 | 391.0 | 2.4 / 17 | 151.1 |
| Plate | v100 | 3.85 | 3.68 | 3003.0 | 854.3 | 13.9 / 47 | 1201.9 |
| Flange | stock | 517.83 | 8.85 | 16006.1 | 12504.8 | 0.0 / 0 | 151.1 |
| Flange | cpu | 290.27 | 12.89 | 8311.3 | 7669.0 | 0.7 / 100 | 151.1 |
| Flange | v100 | 38.14 | 3.25 | 8872.8 | 5821.5 | 21.1 / 100 | 13702.3 |
| Beam | stock | 953.59 | 10.77 | 17123.3 | 13616.3 | 0.0 / 0 | 151.1 |
| Beam | cpu | 1561.27 | 14.53 | 15456.9 | 13757.9 | 0.1 / 100 | 151.1 |
| Beam | v100 | 33.71 | 2.97 | 8239.1 | 4824.1 | 27.0 / 100 | 14542.3 |
| Contact | stock | 3798.59 | 13.24 | 6897.8 | 4199.0 | 0.0 / 0 | 151.1 |
| Contact | cpu | 3834.48 | 15.27 | 5305.9 | 4409.1 | 0.0 / 100 | 151.1 |
| Contact | v100 | 82.12 | 3.06 | 5897.2 | 3310.5 | 54.8 / 100 | 6246.8 |

**Why some CPU rows have a V100 peak.** In round two each CPU run immediately followed a V100 run. NVML already reported activity before process launch. The only nonzero device samples in those CPU runs occurred within the first 0.34 seconds. Device memory stayed at 151.125 MiB. That is consistent with the driver's rolling utilization window. The host-only builds had CUDA hidden and no GPU solver events. Those readings were retained, including the 100% device peaks.

**Which operations ran on the V100.** Both rounds logged FP64 direct solves and verified results for every case. Flexure, Plate and Contact also consumed GPU tetrahedral element and results records. The element and result consumption counts were zero for Flange and Beam. The contact integration log showed parallel host work and no committed contact GPU packets in this benchmark. The V100 result for Contact should not be read as full offload of the contact algorithm.

## Independent application and analytic checks

PrePoMax 3.0.0 ran through its scripting interface, imported the bundled STEP beam, generated a mesh, submitted each solver and reopened results. This is an integration check distinct from the large slotted Beam timing case. A 200 mm beam under 42 MPa pressure with E = 210,000 MPa and ν = 0 has axial displacement −0.04 mm. The CPU check used the [optional pressure filter](../changes/element-pressure.patch) after the initial launcher rejected a surface used to define pressure.

| Solver | Nodes | Elements | Min U1 mm | Mises range MPa |
|---|---:|---:|---:|---:|
| [stock](prepomax/stock.json) | 2117 | 320 | -0.03999999911 | 41.9983 – 42.0021 |
| [cpu](prepomax/cpu.json) | 2117 | 320 | -0.03999999911 | 41.9983 – 42.0021 |
| [v100](prepomax/v100.json) | 2117 | 320 | -0.03999999911 | 41.9983 – 42.0021 |

Also available are the [single C3D10 V100 check](extra/tetra.json), [CPU surface filter test](extra/pressure.json), [out-of-core smoke test](extra/ooc.json), [binary hash inventory](builds.json) and [compilation input hashes](inputs-by-build.json). The out-of-core result demonstrates factor files on a small case. It gives no large-model performance estimate. No claim of external validation or upstream acceptance is made.
