@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem SPDX-License-Identifier: GPL-2.0-only
echo CalculiX 2.24 - CPU trial6 and optional NVIDIA GPU
echo Requires Visual Studio 2022 C++ tools and CUDA Toolkit 12.9.
echo See GPU.md for requirements and NVIDIA cuDSS terms before first use.
echo Use Try_CalculiX_224.cmd instead if you only want the CPU solver.
"%~dp0Try_CalculiX_224.cmd" --with-gpu %*
