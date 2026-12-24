# CalculiX 2.24 · Choose CPU factorization precision before solving

Some bending problems pay for two factorizations. A single-precision factor fails the accuracy check, then the solver starts again in double precision. This preview uses two bending shapes to spot some of those cases before factorization. It keeps the final residual check.

**[Download the source and tests as a ZIP](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/archive/refs/heads/ccx-2.24-precision.zip)** · [Results and instructions](precision/README.md) · [Selector code](source/cpu/source/precision.inc) · [CPU patch](changes/ccx-2.24-cpu.patch) · [Report a problem](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/issues/new)

## Try it

Extract the ZIP to a short, writable local path. Three options are available.

| Open this file | What happens | Needed |
|---|---|---|
| **`Open_results.html`** | Explore 34 measured models offline and replay the decision threshold. Uses saved results only. | A browser |
| **`Test_selector.cmd`** | Compile the actual selector and run 22 checks offline. | Windows x64, [Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/visual-cpp-build-tools/) with Desktop development with C++ and Windows SDK |
| **`Try_CPU_224.cmd`** | Select the clean application folder. Build a separate copy and run three real comparisons automatically. | Same tools, clean [PrePoMax 3.0.0](https://prepomax.fs.um.si/), internet on first use and at least 4 GiB free disk |

Read [LICENSE.md](LICENSE.md) and review the scripts first. The full trial downloads verified Python, CalculiX and MSYS2 packages for a private local build. No GPU, installed Python or manual patching is required. Allow several minutes for compilation.

After **PASS**, open the new **`CCX224-…` folder beside the extracted kit**. Read `demo\report.txt`, double-click **`Start_CPU_224_Precision.cmd`** to launch your separate PrePoMax copy, or run **`Repeat_Benchmark.cmd`** for three pairs each on LongBend and WideBend. Use the new launcher to select the modified solver. Your existing PrePoMax shortcut keeps its original solver.

## What changed in the measurements?

Medians of elapsed solver time in seconds on one Ryzen 9 3950X, 16 requested threads. Only the new precheck changes between columns. Both use the same modified CPU solver with up to 15 corrections on the eligible path.

| Model | Pairs | Precheck off | Auto | Time change |
|---|---:|---:|---:|---:|
| LongBend | 3 | 2.450 | 1.805 | 26.31% less |
| WideBend | 3 | 3.160 | 2.233 | 29.36% less |
| Beam | 2 | 41.948 | 44.262 | 5.52% more |

Both bending cases avoided all three retries. Beam kept mixed precision. A slow first auto run is included. The selector cannot guarantee a speedup.

**Accuracy vs unmodified CalculiX 2.24 with PARDISO.** All 57 comparisons on 34 models passed the recorded tolerances. Among 39 auto runs, the largest differences relative to each reference field peak were 0.000814% in displacement and 0.000402% in stress. [Individual trials](precision/trials.csv) · [Independent rebuild and limitations](precision/README.md)

This is an independent CPU experiment. The [earlier CPU and V100 comparison](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/tree/d799588fb91ca86a99630342a288d9b65133cd4f) remains available. The V100 source is unchanged and the new quick trial runs on CPU. The 2.22 installer does not install this preview.

For developers, see the [review map](changes/README.md), [manual build](BUILD.md), [additional model generator](precision/make_inputs.py) and [five original decks](models). AI assisted implementation, testing, analysis and drafting. The checks include real solver runs and an application readback. Independent replication and upstream review are welcome.

**If setup fails, please [tell us where it stopped](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/issues/new).** Include the first error and your tool versions. Remove private names and paths. Keep project files and full logs private.
