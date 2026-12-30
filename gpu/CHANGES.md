# Changes to CalculiX CrunchiX 2.24 for NVIDIA GPUs

This independent, AI-assisted Windows x64 port was integrated on 2026-12-24.
The baseline is the [official CrunchiX 2.24 source archive](https://www.dhondt.de/ccx_2.24.src.tar.bz2).
Its SHA-256 is

    aacf7a861a3612f742171dfbe6e3dbecf4b1b59ddd1188f3a45fd51b25639005

Follow the [GPU build instructions](README.md) to restore the source locally.
The file lists below refer to the restored `core/source` folder. Retain all
copyright notices and file-specific terms.

## F solver and multi-architecture build, 2026-12-30

The 2026-12-29 F configuration uses the existing modified 2.24 core, the
FP64 engine, mixed-precision iterative refinement and mixed FGMRES.
The F launcher considers the equation count, elongation and coordinate
moments of eligible large hexahedral meshes when selecting an engine.
Its default cap is 24 mixed refinement corrections. Automatic MORTAR
ordering is disabled by default. The original FP64 residual verification
and memory guards remain in the numerical code.

The public adaptation shares one compute capability list across the probe,
matrix solvers, assembly, element and contact code. The launcher uses the
trial6 sibling CPU solver for eligible automatic CPU routes. GPU selection,
logging, runtime checks, the module build and staging now use the new
directory layout. Historical V100 and RTX option and event names are kept
where needed for compatibility. In particular, one message in the unchanged
host-side symbolic code says “Using V100” on any selected device. Read the
launcher's selected device line to identify the actual GPU.

## Version-specific changes

- The build reads the C and Fortran source lists from the 2.24 `Makefile.inc`.
  It adds `buildinfo.c` explicitly, as the upstream makefile does, and compiles
  `ccx_2.24.c` as the entry point. OpenBLAS supplies the external LAPACK routines.
- The port preserves the 2.24 argument lists for input, material damage,
  interface loading, result output and contact. The accelerated parser reads
  connectivity into the local `node` variable used by the 2.24 validation code.
- The parallel contact code calls the shorter 2.24 `slavintpoints` interface.
  It uses the upstream serial path for groups with inactive ties so that the
  surface offsets are propagated in order. The upstream `treatmasterface.f`
  already omits redundant shape evaluations, so it is used unchanged.
- The assembly, postprocessing, contact and matrix bridges support optional
  acceleration and retain their eligibility checks. Profiling and the optional
  experimental contact soft start surround the 2.24 convergence checks.
  The latter remains off by default.
- The build uses one copy of each host helper in `core`. Fifteen formerly
  duplicated files for contact, nearest-neighbor search and the structure
  cache have no second copy in `core/source`.
- `CCX_Auto.exe` dispatches eligible GPU jobs to `CCX_GPU.exe`. The latter
  starts `runtime/ccx_gpu_core.exe`. The first GPU event records the target
  and version. See [routing and overrides](README.md#routing-and-overrides).

## Other source directories

Host adapters, fast I/O and assembly helpers are in `core`. The `gpu`, `fp64`,
`ir` and `gmres` directories contain solver dispatch, iterative code and
cuDSS adapters. The `assembly` and `contact` directories hold CUDA kernels.
The launchers, device checks and input classifier are in `certification/source`.
The build scripts and dependency lists are in this directory and `core`.

## Files changed under core/source (33)

- allocation.f
- cascade.c
- ccx_2.24.c
- ccx_2.24step.c
- checkconvergence.c
- cloads.f
- contact.c
- e_c3d.f
- elements.f
- frd.c
- frdselect.c
- frdvector.c
- gencontelem_f2f.f
- getnewline.f
- mafillsm.f
- mafillsmas.f
- mafillsmasmain.c
- mafillsmmain.c
- mastruct.c
- nodes.f
- nonlingeo.c
- objective_shapeener_dx.f
- pardiso.c
- precontact.c
- readinput.c
- remastruct.c
- results.c
- resultsmech.f
- resultsmech_se.f
- springforc_f2f.f
- springstiff_f2f.f
- tiedcontact.c
- writeobj.f

## Files added under core/source (13)

- ccx_contact_csr_capture.h
- ccx_contact_reduce_bench.h
- ccx_contact_scratch_pool.h
- ccx_contact_sparse_reduce.h
- ccx_cpu_reduction_block.h
- ccx_csr_cached.h
- ccx_csr_linear.h
- ccx_csr_symmetric_cache.h
- ccx_native_bridge.c
- ccx_phase_profile.c
- ccx_phase_profile.h
- gpu_symbolic_host.h
- mkl_service.h
