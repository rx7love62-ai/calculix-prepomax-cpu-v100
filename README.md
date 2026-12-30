# CalculiX 2.24 CPU trial6 for Windows x64

**47 of 55 input files finished sooner** with this experimental Windows CPU patch. In a paired comparison with stock CalculiX 2.24, the sum of elapsed times fell from 157.183 to 101.702 s (35.3% less time). Contact examples showed the largest gains. On the large linear Flange case, stock was faster in both run orders.

[Download the Windows source kit](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/archive/refs/heads/ccx-2.24-cpu-trial6.zip) · [All 55 timings (CSV)](results/cpu-55.csv) · [Methods, accuracy and repeat checks](results/README.md)

## Try it in PrePoMax 3.0.0

1. Extract the ZIP to a short writable path. Run `Try_CalculiX_224.cmd` and select the existing PrePoMax 3.0.0 folder or its Solver subfolder. The first build needs internet access. It checks its downloads, builds stock and trial6 locally and uses five Intel runtime DLLs from that installation.
2. Wait for the beam check to report **0.040 mm axial displacement and 42 MPa axial stress** in both builds. Keep the new solver folder together. [Build and test instructions](BUILD.md)
3. Save your existing solver setting. In **Tools → Settings → Solver → CalculiX executable**, select the printed path ending in `solver\ccx-auto-launch.exe`. Check for a job-specific override. To restore the previous configuration, select your original path.
4. Run a copy of a known model in its own working directory. Compare displacements, stress, reactions and convergence history with your baseline before adopting this experimental version. From the command line, run the launcher with `-i jobname` in the input directory.

## Representative results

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

Ryzen 9 3950X, up to 16 threads requested. Each row uses one paired run of the same input deck. Some of the 55 files share geometry or differ in output requests. Both builds completed all 55. The available numerical checks passed for 54. The cyclic symmetry case `fullseg` remains under review because modal participation factors differed. **For cyclic symmetry work, keep the stock solver while this is investigated.**

## What changed

- The contact integration path can grow temporary storage in larger blocks and process eligible faces in parallel. A spatial index accelerates eligible nearest-neighbour queries with a fallback to the original search.
- The format-1 sparse conversion counts row lengths before filling the matrix. Eligible large systems can reuse PARDISO symbolic analysis after checking the row and column indices and solver settings. Numerical factorization uses current coefficients each time.
- A small double-precision LU path checks its residual and can fall back to PARDISO. Fully coupled temperature–displacement jobs skip this shortcut and the new symbolic reuse path. CalculiX convergence criteria and increment control are unchanged.

This is an independent CPU experiment. No GPU is required. The current kit was checked with command-line jobs. Earlier PrePoMax GUI tests used a different revision. See the [source patch](patches/ccx-2.24-auto.patch), [manifest](patches/manifest.json) and [license](LICENSE.md). AI assisted implementation, test scripting, analysis and writing. Timings and output checks come from actual solver runs.
