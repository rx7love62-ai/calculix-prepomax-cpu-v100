# Windows installer validation, 22 December 2026

These are single runs on one PC with the v1.2.0 installer and the v1.1.0 solver sources. The machine had an AMD Ryzen 9 3950X, 64 GiB RAM, an NVIDIA Tesla V100-SXM2 16 GB, VS 2022 C++ tools, a Windows SDK and CUDA Toolkit 12.9. A second GPU was detected but was excluded from the solver comparison.

## Reproduce the comparison

Follow the [setup guide](README.md) with a clean PrePoMax 3.0.0 copy. **Apply patch and test** runs Flexure. For the larger comparison, select **Flange** and **Run benchmark**. **Open report** displays the elapsed time, ratio, numerical differences and links to local logs for each solver. The Flange input has 361,288 nodes, 328,576 C3D8 elements and 1,078,584 equations. Its SHA-256 is `c2810abd23ff6be37b6ea4f9faf1d254db829bd35a7179342008c5af558e1e99`.

| Model | Stock PARDISO | Optimized CPU | Tesla V100 | CPU ratio | V100 ratio |
|---|---:|---:|---:|---:|---:|
| Flexure | 4.4967 s | 2.0455 s | 2.5564 s | 2.20× | 1.76× |
| Flange | 87.3835 s | 28.2960 s | 13.0740 s | 3.09× | 6.68× |

Times include solver startup through exit. The input, assembly, solution and output are included. GUI operations, meshing, installation and independent validation are excluded. Each row uses the same input and requests 16 threads in each mode. Stock ran first, then CPU, then V100. The small example ran faster on the CPU. The larger example ran faster on the V100. Cache state and other activity can affect single measurements. The earlier v1.1.0 measurements in the project README are a separate series.

## Agreement with stock output

| Model | Mode | Checked values | Maximum displacement difference (mm) | Maximum stress difference (MPa) | Maximum logged backward error |
|---|---|---:|---:|---:|---:|
| Flexure | CPU | 181,396 | 0 | 1e-7 | 1.57e-16 |
| Flexure | V100 | 181,396 | 1e-15 | 1e-7 | 8.53e-16 |
| Flange | CPU | 4,696,747 | 1e-10 | 1e-7 | 1.84e-16 |
| Flange | V100 | 4,696,747 | 1e-14 | 1e-7 | 1.25e-15 |

All four comparisons passed the [documented checks](README.md#check-speed-and-agreement-on-your-own-pc) at the precision printed by CalculiX. The V100 runs reported GPU routing and verified GPU solves. Flexure had three verified solves per optimized mode. Flange had one. These comparisons do not certify other models.

## Application checks

- Automated Windows Forms tests exercised Apply on a CPU-only setup and Run benchmark with the Plate example on the dual-profile installation. Both reached the completed state, enabled the appropriate launch and report controls, and closed normally. Plate passed for CPU and V100 with 232,206 values checked per mode. The Plate run overlapped another build, so its timing is excluded.

- CPU-only and CPU plus V100 setups both completed the automatic test. An invalid application folder and a workspace inside the original folder were rejected before file creation.
- The application check used PrePoMax 3.0.0 in scripted mode with the generated profiles and its Beam_in_tension.STEP example. Both modes generated 320 C3D20 elements and 2,117 nodes, ran a 16-thread job and reopened the result. Minimum axial displacement was −0.0399999991 mm against −0.04 mm expected. Von Mises stress ranged from 41.9983 to 42.0021 MPa against 42 MPa expected. The V100 log identified the device and a verified GPU solve. The original settings file retained its SHA-256.
- The CPU package download path was also tested from an empty download cache during development. The final release tests reused verified packages. A PC without VS 2022 and a complete installation without existing CUDA still require separate testing. Beam and Contact are available for longer benchmark runs. Their earlier solver timings remain in the v1.1.0 series.
