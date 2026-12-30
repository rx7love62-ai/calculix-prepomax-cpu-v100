# License and release review

Follow the [GPU build instructions](README.md) to restore the solver source locally.

Source release for independent testing.

## Existing licenses

[CalculiX](https://www.dhondt.de/index.html) 2.24 is by Guido Dhondt and other
contributors. Its solver source identifies GNU GPL version 2. The respective headers,
including third-party copyright notices and other terms, remain in place. See the
[GPL version 2 text](licenses/GPL-2.0.txt) and [change record](CHANGES.md). The source
files that changed relative to the upstream release have a dated notice. In particular,
the derived element routines in assembly/element_results.cuh, element_stiffness.cuh and
gpu_error_estimator.cuh retain the CalculiX author and license notices.

Original additions are distributed under [GPL version 2 only](licenses/GPL-2.0.txt). Existing component-specific licenses and notices remain in force. No warranty or endorsement is implied.

## External dependencies

This source tree contains no vendor SDK, import library, executable, runtime DLL,
analysis result or user model. A private build uses these separately obtained components.

- The native solver uses MSYS2 UCRT64. It links SPOOLES and the C++ library statically,
  and uses the ARPACK, OpenBLAS, GNU Fortran, OpenMP, GCC, quadmath and winpthreads
  runtimes. The [MSYS2 notices](licenses/msys2) include the individual library terms,
  the LGPL text for quadmath, and applicable GCC Runtime Library Exception texts.
  [GPL version 3](licenses/GPL-3.0.txt) is included for GCC runtime references.
  Package terms and source locations are on the [MSYS2 package site](https://packages.msys2.org/).
- The local NVIDIA installation supplies the GPU driver and CUDA Toolkit. The matrix
  solver also needs NVIDIA cuDSS. Obtain these directly from NVIDIA and review the
  terms supplied with the selected versions. See the [CUDA license](https://docs.nvidia.com/cuda/eula/index.html)
  and [cuDSS downloads](https://developer.nvidia.com/cudss-downloads).
- The launchers and DLLs use Microsoft Visual C++ tools and runtime components.
  The local PrePoMax installation supplies Intel MKL and OpenMP runtime components.
  Obtain the application separately from [PrePoMax](https://prepomax.fs.um.si/downloads/).
  Its code and third-party binary licenses remain separate from the solver sources here.

## Distribution boundary

The GPU modules link against NVIDIA libraries. The native solver loads custom DLLs
at runtime. Some CUDA source files derive from GPL-covered CalculiX code. No
permission to combine and redistribute this executable stack with proprietary
libraries has been established. Review the relevant licenses, applicable exceptions
and any necessary permissions with the rights holders before distributing binaries.
Excluding proprietary DLLs alone does not establish permission to distribute linked
binaries. See [GPL v2 sections 2 and 3](https://opensource.org/license/GPL-2.0).

The local build folder includes third-party binaries and local paths in build logs.
It is intended for use on the build machine. A future binary release would need its
own complete corresponding source, build and installation scripts, runtime notices,
and compliance review for every included component. No such approval is asserted here.

## File-specific notices

The upstream routines fminsirefine.f, ranstarefine.f and ranuwh.f retain
Hugo Pfoertner's copyright and are covered by the [GNU Lesser General Public
License 2.1](licenses/LGPL-2.1.txt) or later as stated in those files.
The MT19937 routine in genrandmain.c carries copyright (C) 1997 Makoto
Matsumoto and Takuji Nishimura. Its notice allows the [GNU Library General
Public License 2](licenses/LGPL-2.0.txt) or later. See the
[LAPACK notice](licenses/LAPACK.txt) for the external math library.
The CUDA routines derived from earlier CalculiX sources retain their original
attribution and dates.
