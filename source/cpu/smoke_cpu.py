"""Run a one-element elastic test in isolated folders with automatic and explicit 2.24 native routing."""
from pathlib import Path
import argparse
import os
import shutil
import subprocess
import tempfile
from build_cpu import BASE, check

# Unit cube. The x=1 face carries uniform unit tension, E=1000, nu=0.
# The analytic displacement of each loaded node is (0.001, 0, 0).
CUBE = """*HEADING
Simple elastic extension
*NODE
1,0.,0.,0.
2,1.,0.,0.
3,1.,1.,0.
4,0.,1.,0.
5,0.,0.,1.
6,1.,0.,1.
7,1.,1.,1.
8,0.,1.,1.
*ELEMENT,TYPE=C3D8,ELSET=E
1,1,2,3,4,5,6,7,8
*NSET,NSET=FIXED
1,4,5,8
*NSET,NSET=LOADED
2,3,6,7
*MATERIAL,NAME=ELASTIC
*ELASTIC
1000.,0.
*SOLID SECTION,ELSET=E,MATERIAL=ELASTIC
*BOUNDARY
FIXED,1,3
*STEP
*STATIC,SOLVER=PARDISO
1.,1.
*CLOAD
LOADED,1,0.25
*NODE FILE
U
*NODE PRINT,NSET=LOADED
U
*END STEP
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--app", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    app = args.app.resolve()
    output = args.output.resolve()
    root = Path(tempfile.mkdtemp(prefix="smoke-", dir=output))
    print(f"Smoke-test files: {root}", flush=True)
    for name, digest in BASE.items():
        if not name.startswith("Solver/"):
            continue
        check(app / name, digest)
        (root / name).parent.mkdir(exist_ok=True)
        shutil.copyfile(app / name, root / name)
    shutil.copytree(output / "payload/SolverCPU", root / "SolverCPU")
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith(
           ("CCX_", "OMP_", "MKL_", "KMP_", "OPENBLAS_", "PASTIX_", "CUDA_"))}
    env.update(OMP_NUM_THREADS="2", OPENBLAS_NUM_THREADS="1", CCX_CPU_GLOBAL="on",
               CCX_CPU_ADAPTIVE="auto", CCX_CPU_CONTACT_TRIAL="off", CCX_CPU_BLOCK_FP64="off",
               TEMP=str(root), TMP=str(root))
    for mode in ("auto", "on", "off"):
        job = root / mode
        job.mkdir()
        (job / "cube.inp").write_text(CUBE, encoding="ascii")
        with (job / "console.txt").open("wb") as log:
            result = subprocess.run([root / "SolverCPU/CCX_CPU.exe", "-i", "cube"], cwd=job,
                                    env=dict(env, CCX_CPU_NATIVE=mode), timeout=90,
                                    stdout=log, stderr=subprocess.STDOUT)
        text = (job / "console.txt").read_text(encoding="utf-8", errors="replace")
        if mode == "off":
            if not result.returncode or "native route unavailable: disabled" not in text or (job / "cube.frd").exists():
                raise SystemExit("Disabling the 2.24 native route must stop before any calculation.")
            print("PASS off: the disabled native route stopped without publishing results.")
            continue
        if (result.returncode or "[CPU] core=native version=2.24" not in text or
                "CalculiX Version 2.24," not in text or "Job finished" not in text):
            raise SystemExit(f"Unexpected route or solver failure ({result.returncode}). See {job / 'console.txt'}")
        if not (job / "cube.frd").read_bytes().rstrip().endswith(b"9999"):
            raise SystemExit("Incomplete results file.")
        displacements = {}
        for line in (job / "cube.dat").read_text(encoding="ascii").splitlines():
            fields = line.split()
            if len(fields) == 4 and fields[0] in ("2", "3", "6", "7"):
                displacements[int(fields[0])] = [float(f) for f in fields[1:]]
        if set(displacements) != {2, 3, 6, 7} or not all(
                abs(u - 0.001) <= 1e-11 and abs(v) <= 1e-11 and abs(w) <= 1e-11
                for u, v, w in displacements.values()):
            raise SystemExit(f"Unexpected displacements: {displacements}")
        print(f"PASS {mode}: four loaded nodes, displacement (0.001, 0, 0), tolerance 1e-11.")


if __name__ == "__main__":
    main()