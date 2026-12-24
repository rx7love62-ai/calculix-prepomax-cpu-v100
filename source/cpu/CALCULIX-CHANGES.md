# Changes to CalculiX CrunchiX 2.24

This independent, AI-assisted Windows x64 CPU port was integrated on 2026-12-24.
The baseline is the [official CrunchiX 2.24 source archive](https://www.dhondt.de/ccx_2.24.src.tar.bz2).
Its SHA-256 is

    aacf7a861a3612f742171dfbe6e3dbecf4b1b59ddd1188f3a45fd51b25639005

The [kit instructions](../../README.md) describe how to restore the source locally.
The file lists below refer to the contents of native/source after restoration.
Keep the copyright notices and individual licenses supplied with the source.

## Scope and version-specific changes

- The CPU code handles input parsing, ASCII FRD output, sparse assembly,
  contact integration, memory accounting, solver dispatch and the PARDISO
  LP64 interface. The separate launcher checks the native executable and
  adapter and starts only the modified 2.24 program.
- The 2.24 main routines supply the extra material, refinement and
  interface-load arguments. The assembly entry points forward the network,
  master-load and pressure data, including on the local contact path.
  Stress verification follows the 2.24 thermal correction.
- Both contact integration entry points and the C++ parallel caller use the
  2.24 argument list. Each worker has two integers per active line and a
  separate list of covered faces. A zero insertion index is tested before
  indexing that list. Inactive ties use the sequential routine so their
  offsets propagate in the official order.
- The upstream 2.24 implementation already removed redundant projection
  work in treatmasterface.f and enlarged the relevant arrays in
  objective_shapeener_dx.f and resultsmech_se.f. Those three files retain
  their upstream bytes. The spring force routine keeps the 2.24 assumed-size
  arguments and uses shape values for the master-face interpolation.
- The native build follows the C and Fortran lists from Makefile.inc and
  separately compiles buildinfo.c and ccx_2.24.c. The upstream compile-time
  string changes on rebuild, so check the inventory of the build used for
  a run. The launcher embeds the actual hashes of that build.
- The additional files one level higher in native/ provide support routines
  and the native build script. The launcher, CPU adapter, vector routines
  and Cartesian grid module are built separately.

## Modified upstream files in native/source (38)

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
- insert.c
- linstatic.c
- mafillsm.f
- mafillsmas.f
- mafillsmasmain.c
- mafillsmmain.c
- mastruct.c
- nodes.f
- nonlingeo.c
- pardiso.c
- precontact.c
- readinput.c
- remastruct.c
- results.c
- resultsmech.f
- slavintpoints.f
- springforc_f2f.f
- springstiff_f2f.f
- tiedcontact.c
- u_calloc.c
- u_free.c
- u_malloc.c
- u_realloc.c
- writeobj.f

## Additional files in native/source (20)

- ccx_contact_csr_capture.h
- ccx_contact_reduce_bench.h
- ccx_contact_scratch_pool.h
- ccx_contact_sparse_reduce.h
- ccx_cpu_reduction_block.h
- ccx_csr_cached.h
- ccx_csr_linear.h
- ccx_csr_symmetric_cache.h
- ccx_memtrace.h
- ccx_native_bridge.c
- ccx_phase_profile.c
- ccx_phase_profile.h
- ccx_structure_cache.h
- contact_capture.h
- contact_parallel.h
- gpu_symbolic_host.h
- local_bulk.h
- local_graph.h
- mkl_service.h
- near_capture.h

The local preparation tree used for the port contained 1,200 upstream files.
The other 1,163 files in that tree matched the upstream bytes, including
non-compilation files. The counts describe source comparison, not the number
of compilation units or files redistributed in a patch kit.
