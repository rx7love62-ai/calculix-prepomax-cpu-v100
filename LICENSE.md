# Licensing and attribution

## Windows installer

The independent installer code in [installer](installer/README.md) and the corresponding PrePoMax_HighSpeed_Patch.exe are distributed under the [GNU General Public License version 2 only](source/cpu/licenses/GPL-2.0.txt), without warranty. The v1.2.0 release includes the corresponding source code and build script. The installer obtains separate packages for a local build at the user's request. Their respective licenses continue to apply. No rights to redistribute the generated solver binaries, upstream source trees, SDKs, PrePoMax application or other third-party software are granted by this installer release. The documentation and screenshot are covered by the benchmark materials terms below.

## Source patches

The source patches in this repository are modifications of [CalculiX CrunchiX 2.22](https://www.dhondt.de/), copyright © 1998–2024 Guido Dhondt and other contributors as identified in the files. The modified solver code in these patches, including the original contributions, is distributed under the [GNU General Public License version 2 only](source/cpu/licenses/GPL-2.0.txt), without warranty. Existing copyright notices, grants and disclaimers remain in effect. The patches identify the modified files and the date of modification.

Version 1.1.0 includes the patches and additional modules needed for a local build. The complete upstream source trees are excluded. The original v1.0.0 package was withdrawn on 20 December 2026. The three upstream routines `dlz.f`, `hybsvd.f` and `cubtri.f` are absent from the patches and from the new package. Review the [CalculiX acknowledgments](https://www.dhondt.de/) and [ACM algorithm terms](https://www.calgo.hosting.acm.org/) before relying on a local build. No permission to redistribute the separately obtained upstream source, a reconstructed tree, SDK components or a linked executable is asserted.

## Benchmark materials

The six original input decks Grid, Flange, Beam, Contact, Plate and Flexure, together with our original reports, documentation and measurement tables, are available under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) to the extent copyright applies. Credit [rx7love62-ai](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100), link to the license and indicate changes. The generator and code excerpts retain their software terms. Third-party rights remain with their respective holders.

## Pipe model credit

The two earlier pipe decks and underlying geometry are excluded from v1.1.0. The following attribution refers to historical results only.

The Tee and Nonlinear tests used [PVC Tee 32mm](https://github.com/FreeCAD/FreeCAD-library/blob/544a254e090eaf7bfbb6a9b69e249dc0d3d29d67/Pipes%20and%20tubes/PVC%20Tee%2032mm.step) by **Javier Castellanos (Mirddyn)**, [original contribution, 17 September 2017](https://github.com/FreeCAD/FreeCAD-library/commit/13d7ff5be0d68af9acbdd6ab93b6c0ab223f6bb6), [FreeCAD Parts Library](https://github.com/FreeCAD/FreeCAD-library), [CC BY 3.0 Unported](https://creativecommons.org/licenses/by/3.0/). The model was meshed with Gmsh at two resolutions. Material data, constraints, loads, analysis steps and output requests were added. No endorsement is implied.

**Correction, 20 December 2026.** The original v1.0.0 materials credited BERSERK, who [reorganized the library in 2020](https://github.com/FreeCAD/FreeCAD-library/commit/5d1105126aec8cbfa5e017241179ec72ab657fea). The STEP file used for these tests matches the 2017 contribution after line ending normalization. This correction supersedes the credit in the original snapshot and withdrawn archive.
