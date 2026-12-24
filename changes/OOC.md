# Optional explicit out-of-core test for the CalculiX 2.24 CPU launcher

This independent experiment changes only launcher/cpu_launcher.cpp.
The solver remains the checked 2.24 x64 LP64 core. The first release
candidate and the separate element-pressure patch are unchanged.

## Prepare a private copy

Start from a standalone copy of the restored 2.24 CPU source directory.
Keep the original installation and reference build intact. In an x64
Native Tools Command Prompt, change to that source/cpu copy and set
PATCH to the absolute path of explicit-ooc.patch. Run

    git -c core.autocrlf=false apply --check "%PATCH%"
    git -c core.autocrlf=false apply "%PATCH%"

Use a private copy of the 12-file SolverCPU directory beside a Solver
directory containing the required oneMKL and OpenMP runtimes. No bundled
solver executable is needed. Set SOLVERCPU to the absolute path of the
private SolverCPU copy and OBJ to the absolute path of a new directory
outside the source tree. To rebuild just the private launcher, run

    python -B -c "import os, pathlib, build_cpu as b; p=pathlib.Path(os.environ['OBJ']).resolve(); p.mkdir(parents=True); b.launcher(p,pathlib.Path(os.environ['SOLVERCPU']).resolve())"

The launcher reads the hashes of the existing native core and CPU adapter
and embeds them in the rebuilt private CCX_CPU.exe.

## Run an explicit test

Use [cube.inp](../examples/cube.inp). Use a new prompt or remove any earlier CCX, MKL and thread overrides.
For a single-thread test, set the following in the command prompt.
Use an existing absolute path on a local fixed drive for SCRATCH and
copy a self-contained input deck into a private working directory.
For the small unit cube in smoke_cpu.py, name the deck cube.inp.

    set "OMP_NUM_THREADS=1"
    set "OMP_THREAD_LIMIT=1"
    set "MKL_NUM_THREADS=1"
    set "OPENBLAS_NUM_THREADS=1"
    set "CCX_NPROC_EQUATION_SOLVER=1"
    set "CCX_NPROC_STIFFNESS=1"
    set "CCX_NPROC_RESULTS=1"
    set "CCX_CPU_SCRATCH_ROOT=%SCRATCH%"
    set "CCX_CPU_PARDISO_MODE=ssd"
    "%SOLVERCPU%\CCX_CPU.exe" cube

Repeat in a separate directory with the same cube.inp and the same
launcher, setting CCX_CPU_PARDISO_MODE=incore. The stock kit launcher
rejects the explicit ssd mode. This option leaves the automatic dispatch
and its capacity checks in place. It does not make larger models eligible.

## Scope and evidence

- The explicit ssd option adds a 2,000 MiB ceiling to the PARDISO
  provider budget. The adapter uses the smaller of this value and its
  current usable memory estimate. This ceiling applies to the provider,
  not total process memory. The existing reserve, scratch, disk space,
  factor file and exit checks stay in place. Optional read optimization
  and the hybrid solver are disabled for the explicit run.
- User-supplied CCX_CPU_COMMIT_MIB, CCX_CPU_PARDISO_MB,
  CCX_CPU_SSD_MIN_READ and CCX_CPU_PARDISO_SSD_FAST remain unsupported
  for this route. No request for one of these limits is silently ignored.
- The launcher requires phase evidence for analysis, numerical
  factorization, solution and release, a positive file count and byte
  count in the provider report, verified solves and the usual completion
  checks. Check for iparm59=2 and effective_mode=ssd in the log. See
  [Intel's oneMKL reference](https://www.intel.com/content/www/us/en/docs/onemkl/developer-reference-c/2026-2/pardiso-iparm-parameter.html)
  and [Intel's OOC guide](https://www.intel.com/content/www/us/en/developer/articles/training/how-to-use-ooc-pardiso.html).
- The local eight-node cube test had twelve equations and one solver
  thread. The adapter found six factor files totaling 2,136 bytes, then
  confirmed release. The scratch parent was empty at exit. The in-core
  and explicit out-of-core results had identical displacement components
  for all eight nodes at the precision stored in the FRD. The DAT files
  matched byte for byte. The four loaded nodes matched (0.001, 0, 0)
  within 1e-11. Both solves reported backward error 4.7034e-17.
- The local test also rejected eight unsupported configurations before
  launching the core. See [the test record](../results/extra/ooc.json).
- This test demonstrates logical factor-file creation. Operating system
  caching can absorb writes. Physical SSD traffic, acceleration,
  large-model memory savings, multi-thread use, nonlinear contact and
  combined operation with other optional patches remain untested.
