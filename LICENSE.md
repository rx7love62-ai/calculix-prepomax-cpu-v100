# Licensing and distribution

## Software

The supplied patches and added solver modules target [CalculiX CrunchiX 2.24](https://www.dhondt.de/), copyright © 1998–2026 Guido Dhondt and other contributors as identified in the sources. The modified solver code in the patches, added modules, scripts and build tools are distributed under the [GNU General Public License version 2 only](source/cpu/licenses/GPL-2.0.txt) without warranty. Keep all original notices, permissions and disclaimers. Component-specific grants remain in effect. See the [CPU notices](source/cpu/NOTICES.md) and [V100 notices](source/gpu/LICENSES.md).

## Models and publications

The original benchmark inputs Flange, Beam, Contact, Plate and Flexure, and our original documentation, report and measurement tables are available under [CC BY 4.0](https://creativecommons.org/licenses/by/4.0/) where applicable. Credit [rx7love62-ai](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100), link to the license and identify changes.

## Local assembly

Use the official upstream archive separately. No rights to redistribute a reconstructed tree or linked binary are asserted. The official archive includes ACM TOMS routines 496, 581 and 584. This kit excludes the three implementations. Review [the upstream acknowledgments](https://www.dhondt.de/), [ACM CALGO terms](https://www.calgo.hosting.acm.org/) and all other applicable terms for your intended use. The independent PrePoMax application, Windows toolchain, Intel libraries, NVIDIA CUDA and cuDSS are obtained separately. Keep the local build outputs outside packages for redistribution.
