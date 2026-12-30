# Build and reproduce on Windows x64

## Local build

Use a clean source ZIP and a local PrePoMax 3.0.0 installation. Start `Try_CalculiX_224.cmd` as described in the [quick start](README.md). The folder picker accepts the application folder or the matching `Solver` folder. The output path is printed and the original PrePoMax copy is used as a read-only source for the five Intel runtime DLLs. The setup works with GCC/gfortran and portable Python. Select a short output path with free space for the private toolchain.

For a scripted build in a new directory:

```bat
Try_CalculiX_224.cmd --prepomax "C:\Apps\PrePoMax 3.0.0" --out "C:\ccx224-trial6" --jobs 8
```

The [official CalculiX 2.24 source archive](https://www.dhondt.de/ccx_2.24.src.tar.bz2), Python x64, MSYS2 UCRT64 packages and Intel headers are retrieved separately and checked by SHA-256. The 26 compiler and runtime package hashes are in [msys2-packages.sha256](tools/msys2-packages.sha256). The five DLL hashes are in [mkl-runtime.json](tools/mkl-runtime.json). `--offline` on the Python build or benchmark step requires those files in the configured cache. `CCX224_CACHE` selects the cache folder.

The stock build uses the official source with PARDISO enabled. The patch build compiles the modified C, C++ and Fortran units and links them with the same remaining objects, using GCC/gfortran 16.2, LP64 indices and double precision. The [manifest](patches/manifest.json) records source-file hashes and the exact patch. The 29 patch entries comprise 16 modifications and 13 additions, including headers. The build compiles 21 translation units and links the C++ runtime statically. The source changes include dated notices. This shifts source line numbers in diagnostics. Build paths and the upstream build timestamp can affect executable hashes.

With stock and patched binaries installed side by side in the private `solver` folder, setup checks both on a one-element beam. Read `demo/verified.json` and `build.log` in the output folder.


## Repeat the contact tests

From the extracted kit, set the build path in these commands to the output folder printed by setup. The example commands use one pair per case. Increase `--rounds` to 3 for medians with alternating run order.

```bat
Try_CalculiX_224.cmd --benchmark --build "C:\ccx224-trial6" --rounds 1 --cases changefric contact16 contact15 contact8_extra
Try_CalculiX_224.cmd --benchmark --build "C:\ccx224-trial6" --rounds 1 --cases contact8 contact9 friction1 hueeber1_mortar ring3
```

The harness checks the [official CalculiX 2.24 test archive](https://www.dhondt.de/ccx_2.24.test.tar.bz2). It uses the original changefric, contact15 and contact16 files. It creates contact8_extra by adding nodal U and NT and element S output at every increment before the end of the step in contact8. It verifies the four input hashes. Both versions use identical files for each pair.

The comparison covers recorded increments, nonlinear iteration and active contact counts and DAT/FRD values. The two explicit examples can have no increment rows. The harness checks for explicit integration in their logs and verifies output value counts. Review the per-run folders and measurements.json. To include slide_pattern, supply `--slide` and the local path of the [original forum input](https://calculix.discourse.group/t/reusing-pardiso-analysis-in-calculix-2-24-and-testing-cudss-on-a-tesla-v100/4436/4) and add slide_pattern to the case list. The 55-file CSV also includes locally generated inputs and other variants. The two commands reproduce the nine package checks, not the full 55-file study.

Use separate directories for simultaneous jobs. The contact path can write `contact_reserve.csv` to the working directory. Leave diagnostic environment variables unset. The solver folder contains the stock executable, the patched executable, the launcher and the required runtime libraries. Keep the output of the local build private. See [licensing](LICENSE.md).
