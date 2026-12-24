# CPU source and dependency notices

**Patch kit.** Run [the preparation step](../../README.md) at the kit root first. The source paths below refer to the local directory created by restore_sources.py. This directory supplies patches and additional modules. Obtain the upstream source separately.

## Source in this directory

* [CalculiX CrunchiX](https://www.dhondt.de/index.html) 2.24 is the basis of the
  native solver. Copyright (C) 1998–2026 Guido Dhondt and other contributors
  as identified in the source. The main program specifies the
  [GNU General Public License version 2](licenses/GPL-2.0.txt). Keep all
  file-specific notices, including those permitting later versions.
  [CALCULIX-CHANGES.md](CALCULIX-CHANGES.md) identifies the baseline and
  dated modifications.
* The upstream routines fminsirefine.f, ranstarefine.f and ranuwh.f in
  native/source retain Hugo Pfoertner's copyright and the
  [GNU Lesser General Public License version 2.1](licenses/LGPL-2.1.txt)
  or later as stated in those files.
* The MT19937 routine in native/source/genrandmain.c carries copyright
  (C) 1997 Makoto Matsumoto and Takuji Nishimura. Its notice allows the
  [GNU Library General Public License version 2](licenses/LGPL-2.0.txt)
  or later.
* The CPU-specific additions include native support code, the launcher,
  numerical adapter, grid code, vector routines and build helpers. The
  interface declarations in native/source/mkl_service.h and openmp.def
  contain local declarations or import names. No Intel implementation or
  SDK header is supplied.
* Original additions are distributed under [GPL version 2 only](licenses/GPL-2.0.txt). Existing component-specific licenses and notices remain in force.

## Components acquired separately

| Component | Boundary and notices |
| --- | --- |
| PrePoMax 3.0.0 and its application files | Supplied by the user's original Windows distribution. The build reads the local files. The application and its settings are separate from the CPU source. See [PrePoMax](https://prepomax.fs.um.si/). |
| CalculiX 2.24 | The modified program is built from restored source. The CPU build and launcher do not require the bundled PrePoMax solver executable. |
| Intel oneMKL and Intel OpenMP | The solver loads the user's local MKL runtime and OpenMP DLL from the original Solver directory. Their binaries and import libraries are excluded from the source set. Retain the applicable vendor terms. |
| Microsoft Visual C++ tools, CRT and OpenMP | MSVC and the Windows SDK are external build tools. The MSVC targets use the static CRT. The local grid solver uses vcomp140.dll from the application. Review the terms for these components before sharing a binary build. |
| MinGW-w64 and winpthreads | Supplied by UCRT64. See [MinGW-w64](licenses/MinGW-w64.txt), [runtime notices](licenses/MinGW-runtime.txt), [ZPL](licenses/MinGW-ZPL.txt) and [winpthreads](licenses/Winpthreads.txt). |
| GCC, libstdc++, libgcc, libgomp and libgfortran | The UCRT64 build links libstdc++ statically and loads the other listed runtimes dynamically. See the [GPL version 3](licenses/GPL-3.0.txt) and [GCC Runtime Library Exception](licenses/GCC-exception-3.1.txt) supplied with those packages. These texts apply to the relevant components. |
| libquadmath | Supplied by UCRT64. The package includes the [LGPL version 2.1](licenses/LGPL-2.1.txt). |
| SPOOLES 2.2 | The native build links the single- and multi-threaded UCRT64 archives statically. See the [package notice](licenses/SPOOLES.txt). |
| ARPACK, OpenBLAS and LAPACK | The native build uses UCRT64 libraries. See the [ARPACK](licenses/ARPACK.txt), [OpenBLAS](licenses/OpenBLAS.txt) and [LAPACK](licenses/LAPACK.txt) notices. |

The notices above reflect the reference packages. Check the licenses that
come with any replacements. No compiler, application executable, third-party
runtime, model archive or generated binary is included in this source directory.

Before sharing binaries, confirm the permissions for the combined build,
the applicable source obligations and the redistribution terms for each
library. In particular, a successful local build or an available download
link does not itself establish redistribution rights. The upstream programs
carry their own disclaimers of warranty.
