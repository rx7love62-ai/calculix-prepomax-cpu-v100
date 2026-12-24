# CalculiX 2.24 CPU solver for PrePoMax 3.0.0 on Windows x64

This is an independent, AI-assisted build for self-contained static PARDISO
analyses with ASCII output. The launcher only runs the modified 2.24 core.
The local PrePoMax installation supplies runtime libraries. Its bundled
solver executable is never copied, modified or launched by this CPU build.

## Prepare the source

From the [kit root](../../README.md), use the [official 2.24 archive](https://www.dhondt.de/ccx_2.24.src.tar.bz2)
and choose a new working directory. For example, in a Windows command prompt,
run the following commands with the archive in the kit root.

```bat
python -B restore_sources.py --archive ccx_2.24.src.tar.bz2 --out ..\ccx-work
cd /d ..\ccx-work\source\cpu
```

The build reads an existing PrePoMax installation and creates a new SolverCPU
directory outside it. It does not install software or change application
settings. No GPU or CUDA installation is needed.

See [component and license notes](NOTICES.md) and [changes to CalculiX](CALCULIX-CHANGES.md)
before redistributing anything. The generated folder includes third-party
binaries from your machine. Treat it as a local build.

## Requirements

* An unmodified [PrePoMax 3.0.0](https://prepomax.fs.um.si/downloads/) Windows
  distribution with Solver and Meshers/Netgen intact. The build verifies the
  selected Intel and Microsoft runtime files by SHA-256.
* Python 3.10 or later with the standard library. Python 3.13.9 was tested.
* The [Microsoft x64 C++ tools](https://learn.microsoft.com/en-us/cpp/build/how-to-enable-a-64-bit-visual-cpp-toolset-on-the-command-line)
  with a Windows SDK. The tested compiler was MSVC 14.44.35207 with
  Visual Studio 2022 Build Tools 17.14.38. Use its **x64 Native Tools Command Prompt**.
* [MSYS2 UCRT64](https://www.msys2.org/docs/environments/) with GCC, G++,
  GFortran, binutils, the MinGW-w64 runtime, SPOOLES, ARPACK and OpenBLAS.
  Install the matching 64-bit UCRT packages from one consistent environment.
  The UCRT64 terminal can install the packages with the following command.

```sh
pacman -S --needed mingw-w64-ucrt-x86_64-toolchain mingw-w64-ucrt-x86_64-gcc-fortran mingw-w64-ucrt-x86_64-spooles mingw-w64-ucrt-x86_64-arpack mingw-w64-ucrt-x86_64-openblas
```

The 2.24 port was built with the MSYS2 GCC 16.2.0 toolchain (Rev6).
The build checks seven UCRT64 runtime DLLs against the reference hashes in
build_cpu.py. For another trusted version of those packages, review the
difference before using --allow-runtime-update. The option prints changed
runtime hashes and retains the PrePoMax library checks. Test the new build.

## Build

In the **x64 Native Tools Command Prompt**, change to this source directory.
The example paths are placeholders. Set APP, UCRT and OUT to match your system.
Use short paths and a separate, fresh output directory. Keep the Windows
compiler tools ahead of MSYS2 on PATH. The native build selects the UCRT64
compilers by absolute path.

```bat
set "APP=D:\Apps\PrePoMax v3.0.0"
set "UCRT=D:\msys64\ucrt64"
set "OUT=D:\ccx-cpu-build"
python -B build_cpu.py --app "%APP%" --toolchain "%UCRT%" --output "%OUT%" --jobs 4
```

The job count (1 to 16) controls native compilation only. By default the build
creates a local OpenMP import library from the names listed in openmp.def.
An existing x64 Intel OpenMP import library can be supplied with --iomp-lib.
This changes the build inputs. No separate Intel SDK was used for the default build.

A successful build writes 12 files to **%OUT%\payload\SolverCPU** and a
SHA-256 inventory to **%OUT%\payload-sha256.json**. Build logs under native-build
are local diagnostics and can contain local paths. Keep them outside the source
distribution. The launcher pins the native executable and the CPU DLL by their
actual hashes. Rebuild them together.

| Output group | How it is produced |
| --- | --- |
| CCX_CPU.exe | MSVC launcher with CPU input checks, isolated execution and result checks |
| ccx_cpu.dll and ccx_cpu_grid.dll | CPU solver adapter and optional Cartesian grid solver |
| ccx_cpu_native.exe | Modified LP64 CalculiX 2.24 compiled with UCRT64, linked with SPOOLES and runtime libraries |
| Seven lib*.dll files | Copied from the selected UCRT64 bin directory |
| vcomp140.dll | Copied from the checked Meshers/Netgen folder |

## Check the build

Run the following command in the same prompt. It copies only the solver
components needed for the test into a new folder under OUT.

```bat
python -B smoke_cpu.py --app "%APP%" --output "%OUT%"
```

The test runs an eight-node unit cube with two solver threads. Automatic
and explicitly enabled native runs must show the 2.24 banner, complete the
step, publish a closed ASCII FRD and produce a displacement of (0.001, 0, 0)
at the four loaded nodes within absolute tolerance 1e-11. A third invocation
with CCX_CPU_NATIVE=off must stop without producing an FRD. The dispatch
check needs at least 4 GiB of available physical and commit memory. This
small elastic test does not exercise contact or symbolic reuse.

## Use with a separate test copy

Use the installation instructions supplied with the release to prepare a
separate application copy. SolverCPU must sit beside the original Solver
folder in that copy. Keep all original Solver files together. Select
**SolverCPU\CCX_CPU.exe** for CalculiX, choose ASCII results and use 16 CPU
threads to match the recommended profile. A local settings file is separate
from the 12 build outputs.

The recommended profile sets these four variables before starting PrePoMax.

```bat
set "CCX_CPU_GLOBAL=on"
set "CCX_CPU_ADAPTIVE=auto"
set "CCX_CPU_CONTACT_TRIAL=off"
set "CCX_CPU_BLOCK_FP64=off"
```

Start with a clean environment without extra solver overrides. The launcher
rejects unsupported procedures, input features, resource limits and failed
identity checks. It also stops if CCX_CPU_NATIVE=off. Check stderr and the
process exit code before opening an earlier result in the same directory.

For a contact increment with separation or unconfirmed activity, the
launcher discards the first result. It repeats the calculation on the same
pinned 2.24 core with contact acceleration, structure and factor reuse
disabled. The second run must independently pass the publication checks.
A log line containing contact_policy=native_replay marks this boundary.
Include both runs in timings and use the final run to describe the result.

## How to read the console

The line containing core=native version=2.24 identifies the selected route.
Check the CalculiX Version 2.24 banner, the verified solve records, the
closed FRD and the final publication message. The reuse field on the
launcher line indicates eligibility. Count actual events in the solver log.

| Evidence | Interpretation |
| --- | --- |
| [CCX-STRUCTURE] event=hit | The saved matrix structure matched an exact input snapshot. |
| [CCX-symmetric-csr] reuse=1 or 2 | CSR indices matched. A value of 2 also means the coefficients matched byte for byte. |
| [CCX-csr-conversion] route=native_exact_pattern_reused | The asymmetric CSR conversion reused its index map. |
| CPU_PARDISO REPEAT_PATTERN reused=1 | The symbolic plan was retained. Check the same factor number for successful phases and VERIFIED, and exclude a subsequent REPEAT_FALLBACK. |
| REPEAT_PHASE phase=11, 22, 33 | Symbolic analysis, numerical factorization and solution, respectively. A reused symbolic plan can still run 22 and 33. |
| ADAPT_HIT, SCALE_ACCEPT, LOCAL_ACCEPT, GLOBAL_ACCEPT | Successful numerical reuse or correction. ADAPT_PLAN alone records a decision that may still be rejected. |
| WALL_ACTIVE followed by WALL_CHECK ok=1 | A single-precision factorization was refined and checked against the double-precision equations. |
| CPU_PARDISO VERIFIED | The linear solve passed its backward-error check. Review convergence, reactions, moments and engineering quantities separately. |

For the repeated-equation path, the provider checks the entire CSR index
arrays, dimension, matrix type, index base, thread count, dynamic setting and
solver controls. It also checks coefficient scales and operating memory.
The ordinary admission checks require auto mode, one right-hand side, at
least 10,000 equations and more than 8,192 MiB of usable budget. Other
conditions can prevent admission. Changing coefficient values can trigger
a new numerical factorization while preserving the symbolic plan.

See source/repeated.inc, source/adaptive.inc, source/mixed.inc and
source/guard.c for the detailed checks. A small linear residual does not
establish engineering accuracy for an ill-conditioned system, a change in
contact state or nearly cancelling reaction forces. Compare with a trusted
reference using identical inputs and inspect absolute differences when a
quantity is close to zero.

Close the test copy and start the original PrePoMax application to return
to the original installation.
