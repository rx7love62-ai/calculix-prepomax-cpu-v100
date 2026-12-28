# CalculiX 2.24 automatic CPU patch

A Windows x64 source patch that cuts overhead in small repeated solves and reduces working storage for general sparse matrices. It uses the ordinary CalculiX input and output formats. It runs as a separate solver in PrePoMax 3.0.0.

## Quick start

1. [Download and extract the source kit](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/archive/refs/heads/ccx-2.24-auto.zip).
2. Double-click **Try_CalculiX_224.cmd** and select your [PrePoMax 3.0.0](https://prepomax.fs.um.si/downloads/) folder. The setup obtains verified build inputs, compiles locally and compares a beam with the original 2.24 build. The expected result is **0.040 mm** displacement and **42 MPa** stress.
3. The setup prints the path to `solver\ccx-auto-launch.exe`. In PrePoMax, set it at **Tools → Settings → Solver → CalculiX executable**. To use CalculiX directly, run that path with `-i jobname` from the input directory.

The first run needs internet access, a short writable path and room for a private toolchain and build. The kit uses Windows 10/11 x64, GNU UCRT64 tools, and the oneMKL runtime files from your PrePoMax 3.0.0 installation. [Build details and reproducible benchmark](BUILD.md).

**If setup stops or results differ, please report it.** Include the Windows and PrePoMax versions, the first error line, and the solver log excerpt if it can be shared. [Open a GitHub issue](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/issues/new).

## What the patch changes

- It keeps existing work partitions and reduction order. Short loops run directly and small copies and fills avoid allocating thread work tables.
- For supported systems of at most 96 equations, a pivoted double-precision LU solves the current matrix. A componentwise backward-error check controls acceptance. PARDISO handles the fallback and the sparse cases.
- The general nonsymmetric format-3 path constructs row-sorted CSR in two passes. It keeps the original coefficient filter and stores the diagonal. A layout outside the supported ordering goes through the original conversion.
- OpenBLAS starts with a small worker budget for standalone input decks of up to 4 MiB. CalculiX restores its configured worker budget before analysis. Larger decks and decks with external input files use normal startup. The bounds were selected on the measured workstation.

The [patch](patches/ccx-2.24-auto.patch) and [file hashes](patches/manifest.json) show the exact changes against the official archive. The source kit follows [GPL v2 and the stated third-party terms](LICENSE.md).

## Measurements

The [results](results/README.md) give three paired wall-clock runs on a Ryzen 9 3950X with 16 threads requested. The speedup depends on the job. In the smallest repeated solves, thread management and solver setup made up most of the original run time. The mortar case was larger and had a smaller relative improvement. The measured times include the CalculiX input, analysis and output stages.

AI assisted development, code review, verification tools and writing. Validation ran both builds on the same inputs and checked mesh and results, increment and contact histories, and sparse matrix traces. PrePoMax integration was checked in a separate copy through its application job and result interfaces.

