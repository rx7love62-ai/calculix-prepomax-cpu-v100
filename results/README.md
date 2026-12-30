# CPU comparison against stock CalculiX 2.24

**47 of 55 input files finished sooner** with this experimental Windows CPU patch. In a paired comparison with stock CalculiX 2.24, the sum of elapsed times fell from 157.183 to 101.702 s (35.3% less time). Contact examples showed the largest gains. On the large linear Flange case, stock was faster in both run orders.

## Same-input comparisons

| Input | Stock prep* | Trial6 prep* | Stock rest* | Trial6 rest* | Stock total | Trial6 total | Speedup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| changefric | 0.040 | 0.045 | 11.307 | 0.336 | 11.346 | 0.381 | 29.79× |
| contact16 | 0.035 | 0.053 | 10.341 | 1.805 | 10.376 | 1.858 | 5.58× |
| contact15 | 0.021 | 0.035 | 10.110 | 1.655 | 10.131 | 1.690 | 5.99× |
| contact8 (extra output) | 0.021 | 0.033 | 5.143 | 0.294 | 5.163 | 0.327 | 15.78× |
| Plate | 0.674 | 0.737 | 1.213 | 1.259 | 1.887 | 1.996 | 0.95× |
| Flexure | 0.517 | 0.575 | 2.368 | 2.430 | 2.885 | 3.005 | 0.96× |
| Flange | 12.460 | 12.512 | 48.300 | 52.863 | 60.760 | 65.374 | 0.93× |

Times are in seconds. Total time was measured from process launch to exit, including input, assembly and output. Speedup is stock total divided by trial6 total. A value below 1 means stock finished sooner.

\* The split is an estimate from file creation times. Preparation runs from log creation just before launch to the first FRD header after initial input processing. The rest includes contact preparation, matrix construction, solution, output and shutdown. It is not a timer for factorization alone. Rounding can affect the sums.

## First paired run for each of 55 distinct input files

| Interval | Stock (s) | Trial6 (s) | Saved (s) | Ratio | Faster | Slower |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Startup (est.) | 1.302 | 2.478 | -1.176 | 0.525× | 0 | 55 |
| Initial input processing (est.) | 15.759 | 15.648 | 0.111 | 1.007× | 47 | 8 |
| Preparation subtotal (est.) | 17.061 | 18.126 | -1.065 | 0.941× | 0 | 55 |
| Remaining work (est.) | 140.122 | 83.576 | 56.546 | 1.677× | 51 | 4 |
| **Launch to exit (measured)** | 157.183 | 101.702 | 55.481 | 1.546× | 47 | 8 |

[All 55 rows as CSV](cpu-55.csv). Startup ends when the initial DAT file is created. Input processing continues to the first FRD header. These two rows make up the preparation subtotal. Only add the subtotal and the remaining work. The two CalculiX log-time columns are internal totals that overlap these intervals. Never add them to the launch-to-exit measurements.

The host was a Ryzen 9 3950X on Windows x64 with 16 CPU threads requested. Both solvers were built from CalculiX 2.24 with PARDISO. The launcher is part of trial6 elapsed time. Each pair used identical input bytes. There were 9 baseline files, 13 additional analyses or output variants, one large linear case and 32 further official examples. The ratio of sums depends on this mix. The inputs include related models. Small fractions of a second may reflect run-to-run variation. These are separate from the December 28 patch and GPU comparisons.

The first Flange comparison used trial6 before stock. In the reverse order the same input took 59.550 s on stock and 64.169 s on trial6. This second pair is excluded from the totals.

### Numerical checks

Both builds finished all 55 jobs. For the available output fields we used an absolute difference limit of max(1e-8, 1e-5 × |stock value|) for numeric entries. We compared the recorded increments and iteration/contact counts where applicable. Date, time, host and compilation time are excluded from the FRD field comparison. Two cases required additional parsing of continuation lines or totals. Explicit jobs can have empty increment histories.

54 comparisons passed. In `fullseg`, all 30 eigenvalue/frequency rows agreed within tolerance, but 18 of 30 participation-factor rows differed. A stock-to-stock rerun also showed differences. The mode shapes and repeated eigenspaces need further checking. This case remains in the timing totals and is marked `review` in the CSV.

### Partial large contact run, excluded from the totals

| Large contact example | Stock (s) | Trial6 (s) | Ratio |
| --- | ---: | ---: | ---: |
| Initial preparation (est.) | 12.960 | 13.694 | 0.95× |
| Remaining work to iteration 5 (est.) | 402.038 | 153.420 | 2.62× |
| Launch to iteration 5 (observed) | 414.998 | 167.114 | 2.48× |

This was one separate paired experiment stopped at the fifth Newton iteration of the **first increment**. The two CVG files matched through those five rows. The observation interval was approximately 0.05 s. There is no full-job timing or final stress comparison for this case. The input is private.

### Independent rebuild checks, excluded from the totals

The source kit produced a fresh stock and patched build. Both passed the [one-element beam check](beam.json). The following are additional single paired runs from the build check. Use [these commands](../BUILD.md) to repeat them. `contact8_extra` requests additional fields. The ordinary `contact8` uses the official input unchanged.

| Input | Stock (s) | Rebuilt trial6 (s) | Speedup | DAT values | FRD values |
| --- | ---: | ---: | ---: | ---: | ---: |
| changefric | 12.703 | 0.398 | 31.93× | 0 | 9600 |
| contact16 | 13.333 | 2.360 | 5.65× | 800 | 200 |
| contact15 | 13.204 | 2.373 | 5.56× | 800 | 200 |
| contact8_extra | 7.186 | 0.434 | 16.56× | 456 | 10032 |
| contact8 | 5.361 | 0.352 | 15.23× | 456 | 0 |
| contact9 | 4.844 | 0.283 | 17.14× | 184 | 0 |
| friction1 | 0.321 | 0.258 | 1.24× | 200 | 0 |
| hueeber1_mortar | 4.150 | 3.444 | 1.21× | 1056 | 0 |
| ring3 | 0.332 | 0.231 | 1.44× | 32 | 0 |

The nine pairs passed their output checks. The small explicit cases checked output fields even when their STA histories were empty. The rebuild checks establish that the packaged code runs on these examples. Timings may vary on other machines.

Original measured executable SHA-256 identifiers

- Stock 2.24 — `ca75c91568d015938e496c553dfdcc41ac052410b9428072bf3f39dc2e1a0021`
- CPU trial6 — `5c2d47ec6bc49d034405759cb12c019e3d9ad18c90b2e141222a9ade792d5390`

The source kit retains the algorithms and adds change notices. Local compiler paths and build timestamps can change binary hashes.
