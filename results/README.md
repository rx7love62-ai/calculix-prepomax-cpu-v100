# Windows CPU measurements

Median of three launch-to-exit runs per case on a Ryzen 9 3950X with 16 threads requested. Both executables were built from the same official CalculiX 2.24 source and runtime set. [Individual timings and input hashes](measurements.json).

| Model | Stock (s) | Patched (s) | Speedup | Stock peak commit (MiB) | Patched peak commit (MiB) |
|---|---:|---:|---:|---:|---:|
| contact8 | 4.950 | 0.168 | 29.54× | 2209 | 284 |
| contact9 | 4.574 | 0.138 | 33.09× | 2209 | 284 |
| friction1 | 0.270 | 0.203 | 1.33× | 2209 | 284 |
| hueeber1_mortar | 3.632 | 3.107 | 1.17× | 2481 | 534 |
| ring3 | 0.320 | 0.071 | 4.52× | 2209 | 284 |
| slide_pattern | 0.522 | 0.062 | 8.38× | 2226 | 292 |

The Windows process peak-commit numbers are from a separate allocator-instrumented build. The working-set figures and CSR allocation counts are in [timing-and-memory.json](timing-and-memory.json). In the mortar case the six CSR layouts and coefficients sent to the solver matched the original byte for byte. CalculiX requested 118,398,552 bytes of work arrays across these conversions before the patch and 88,639,848 bytes with the patch.

All 18 timed pairs passed the increment history, active contact count and DAT/FRD comparison. The six cases use the original inputs for timing. Additional runs requested displacement, stress and temperature output where applicable. For slide_pattern, the PARDISO-format CSR handoff contained three layouts with 38 equations and 333 stored CSR entries including the diagonal. The printed results and convergence history passed. Small-solver rounding differences appeared in some later coefficients. Repeating with PARDISO on both sides restored bit identity in those coefficients.

In a separate check, the Flange model with 1,078,584 equations took 58.98 s with the stock 2.24 build. The patched executable took 58.14 s with normal startup and 64.57 s with low-memory startup. These were single runs. The launcher selects normal startup for this input.

[Beam smoke check](beam-cli.json) obtained +0.040 mm and 42 MPa with both builds. In an isolated [PrePoMax 3.0.0 readback](prepomax.json), the C3D20 and C3D10 beams each produced about −0.040 mm in compression. Peak von Mises stress was 42.0021 MPa for C3D20 and 41.9996 MPa for C3D10. The analytic stress was 42 MPa.
