# Build and reproduce on Windows x64

## Local build

Use a clean source ZIP and a local PrePoMax 3.0.0 installation. Start `Try_CalculiX_224.cmd` as described in the [quick start](README.md). The folder picker accepts the application folder or the matching `Solver` folder. The output path is printed and the original PrePoMax copy is used as a read-only source for the five Intel runtime DLLs. The setup works with GCC/gfortran and portable Python. Select a short output path with free space for the private toolchain.

For a scripted build in a new directory:

```bat
Try_CalculiX_224.cmd --prepomax "C:\Apps\PrePoMax 3.0.0" --out "C:\ccx224-auto" --jobs 8
```

The [official CalculiX 2.24 source archive](https://www.dhondt.de/ccx_2.24.src.tar.bz2), Python x64, MSYS2 UCRT64 packages and Intel headers are retrieved separately and checked by SHA-256. The 26 compiler and runtime package hashes are in [msys2-packages.sha256](tools/msys2-packages.sha256). The five DLL hashes are in [mkl-runtime.json](tools/mkl-runtime.json). `--offline` on the Python build or benchmark step requires those files in the configured cache. `CCX224_CACHE` selects the cache folder.

The stock build uses the official source with PARDISO enabled. The patch build compiles the modified C files and links them with the same remaining objects, using GCC/gfortran 16.2, LP64 indices and double precision. The [manifest](patches/manifest.json) records source-file hashes and the exact patch. The published sources add a change notice to the modified upstream files. This shifts source line numbers in diagnostics. Build paths and the upstream build timestamp can affect executable hashes.

With stock and patched binaries installed side by side in the private `solver` folder, setup checks both on a one-element beam. Read `demo/verified.json` and `build.log` in the output folder.

## Six forum cases

Run three paired repeats from the extracted kit after setup:

```bat
Try_CalculiX_224.cmd --benchmark --build "C:\ccx224-auto"
```

This fetches the five exact inputs from the [official 2.24 test archive](https://www.dhondt.de/ccx_2.24.test.tar.bz2). To add `slide_pattern.inp`, save the original input from [octavianS's forum reply](https://calculix.discourse.group/t/reusing-pardiso-analysis-in-calculix-2-24-and-testing-cudss-on-a-tesla-v100/4436/4) separately and add `--slide "C:\models\slide_pattern.inp"`. The exact checked file has SHA-256 `6e466be64e7bf0fe2a5c93daadfca351bfb41b19c0806bfadf170232882f7990`. It has 2,197 bytes. Use the original line endings when saving the file.

The harness alternates original and patched processes, records elapsed times and compares the increment history, active contact counts, DAT results and FRD records. It preserves per-run output under the new benchmark directory. The larger Flange, analytical application checks and separate allocator measurements are recorded in the [results](results/README.md).

`CCX_AUTO_LOW_STARTUP=0` selects normal startup. A value of `1` selects low-memory startup where the solver thread request is a positive integer. Close competing workloads when measuring solver time.

