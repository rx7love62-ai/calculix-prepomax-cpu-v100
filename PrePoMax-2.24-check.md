# Check a PrePoMax 3.0.0 solver installation with a compression test

[CalculiX 2.24 source and instructions](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/tree/9f0efd3d89c61af71c6fa18c008a184f0b1b3c2a) · [Exact test script](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/blob/9f0efd3d89c61af71c6fa18c008a184f0b1b3c2a/tools/beam_check.py) · [Recorded CPU comparisons](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/tree/9f0efd3d89c61af71c6fa18c008a184f0b1b3c2a/precision)

This test answers two questions. Did PrePoMax actually call CalculiX 2.24? Does it read back a simple result that can be checked by hand?

## Expected result

Use a 200 × 20 × 10 mm rectangular beam, aligned along X. Set the elastic modulus to 210,000 MPa and Poisson’s ratio to zero. Clamp the face at X = 0 and apply 42 MPa inward pressure on the opposite end in a linear static step. Zero Poisson’s ratio allows uniform axial compression even at the fixed end.

- Axial strain is −42 / 210,000 = −0.0002.
- The free end moves by −0.0002 × 200 = **−0.040 mm**.
- For this uniaxial state the von Mises stress is **42 MPa**.

You can also set up this example manually with the bundled solver. For a controlled comparison use the same mesh, load and units each time.

## Reproduce on Windows

After `Try_CPU_224.cmd` reports PASS, open a **Command Prompt** in the newly created work folder containing `Start_CPU_224_Precision.cmd`. Use fresh output directory names. These two independent checks call the same launcher as the application shortcut, using its script mode. The script imports the supplied STEP file, meshes it, applies pressure, solves, opens the result and checks the values. It closes the test application automatically.

```bat
mkdir job-auto
Start_CPU_224_Precision.cmd --script "%CD%\src\tools\beam_check.py" --scriptArgs "auto default" -f "%CD%\PrePoMax\Models\Beam_in_tension.STEP" -u MM_TON_S_C -g No -x Yes -w "%CD%\job-auto" --report "%CD%\job-auto\run.json" --timeout 150
type job-auto\readback.json
```

Open a new Command Prompt in the **same work folder** for the tetrahedral check.

```bat
mkdir job-tet
Start_CPU_224_Precision.cmd --script "%CD%\src\tools\beam_check.py" --scriptArgs "tet default" -f "%CD%\PrePoMax\Models\Beam_in_tension.STEP" -u MM_TON_S_C -g No -x Yes -w "%CD%\job-tet" --report "%CD%\job-tet\run.json" --timeout 150
type job-tet\readback.json
```

Check the final exit status and the numerical values. An intermediate JSON file by itself is insufficient. Look for `CalculiX Version 2.24`, `CPU_PARDISO VERIFIED` and `Job finished` in each `job_output.txt`. The solver path in `readback.json` should end in `SolverCPU\CCX_CPU.exe`, the job status should be `OK` and the results should contain all nodes and elements. Keep paths and full logs private.

## Public archive readback

The [public ZIP](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/archive/refs/heads/ccx-2.24-precision.zip) was checked against revision `9f0efd3d89c61af71c6fa18c008a184f0b1b3c2a`. The branch archive retrieved without authentication contained 355 files, all byte-for-byte matches. The selector passed 22 isolated checks. A private build from the retrieved source passed the three paired solver examples. I then ran the two application tests below with 16 threads on the same Ryzen 9 3950X workstation.

| Mesh | Nodes | Elements | Min U1, mm | Peak von Mises, MPa | Linear backward error |
|---|---:|---:|---:|---:|---:|
| C3D20, automatic | 2,117 | 320 | −0.040000 | 42.002102 | 1.5853 × 10⁻¹⁶ |
| C3D10, Netgen | 2,721 | 1,229 | −0.040000 | 41.999599 | 1.0357 × 10⁻¹⁶ |

Both jobs completed, the mesh and result counts matched and the original settings file in the trial copy stayed unchanged. These meshes have fewer than 30,000 equations, so they check integration only. For precision selection use `Repeat_Benchmark.cmd`, which tests larger bending cases.

A separate cold-cache setup on this host took about 136 seconds including dependency retrieval, compilation and three paired smoke tests. VS 2022 C++ tools, Windows SDK and PrePoMax 3.0.0 were already present. I supplied the path directly. Network and build times vary. AI assisted the automated tests. Independent third-party replication remains open.

Software and scripts are covered by the [preview license notes](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/blob/9f0efd3d89c61af71c6fa18c008a184f0b1b3c2a/LICENSE.md). Original text and tables © rx7love62-ai, CC BY 4.0.