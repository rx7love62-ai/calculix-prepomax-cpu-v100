# Additional runs after rebuilding

The original suite uses the stock CalculiX solver shipped with PrePoMax 3.0.0. Times are seconds from solver launch to exit. Each cell is one observation on a shared workstation. These additional runs were made from a separate extraction of the tested source archive. The full archive was subsequently withdrawn. See the [distribution update](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/tag/v1.0.0) and [corrected model credit](../LICENSE.md#pipe-model-credit).

| Model | Stock | CPU | V100 | Stock rerun | CPU rerun | V100 rerun |
|---|---:|---:|---:|---:|---:|---:|
| Flange |75.43|19.31|10.53| — | — |13.64|
| Beam |117.41|79.69|10.34| — | — |12.56|
| Tee |62.53|18.65|12.12| — | — |14.64|
| Nonlinear tee |14.35|6.23|4.22|14.78|8.11|4.71|
| Contact |286.16|187.56|24.98| — | — |28.15|
| Regular grid, separate technique |512.23|23.46|7.23| — | — |8.02|

A dash means the original reference was retained or that configuration was not repeated. All six rebuilt V100 and the rebuilt nonlinear CPU comparisons passed the printed-field and history checks. Nine of the 30 locally staged binaries had different hashes after recompilation. The timing data do not isolate the effect of build differences, caching or concurrent activity.

On the nonlinear tee, run-to-run differences in CPU time are comparable with the measured effect of the reuse switch. The reduction in symbolic analyses from three to one is directly observable. Keep the numerical factorization and check the current equation.

The regular-grid example is excluded from the headline. The PDF and original measurement tables contain it separately. Do not infer a universal speedup or error bound from these examples. See the [measurement table](measurements.csv) and [reported checks](validation.csv).

The code, tests and write-up were developed with AI assistance. Timings and field comparisons come from local solver runs.
