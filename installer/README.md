# PrePoMax High Speed Patch for Windows x64

This independent setup program adds two optional CalculiX 2.22 solver profiles to a separate copy of PrePoMax 3.0.0. The original executable, solver, meshers and settings stay in their original folder. The CPU option works without a GPU. The GPU option targets NVIDIA Tesla V100.

[Download PrePoMax_HighSpeed_Patch.exe](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/download/v1.2.0/PrePoMax_HighSpeed_Patch.exe) · [Checksums](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/download/v1.2.0/SHA256SUMS.txt) · [Release and source](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/tag/v1.2.0)

> **Couldn't install the patch? [Please report the problem here](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/issues/new?template=installation-problem.yml).**
>
> I'd really appreciate a short report, even if you only know where setup stopped. It helps me make installation easier for everyone. GitHub reports are public. Please remove personal details and file paths, and keep your models and full logs private.

## First run

1. Start with a **fresh, trusted Windows x64 extraction of PrePoMax 3.0.0**, including its original Solver folder and default settings.bin. The checks in [base.json](base.json) cover the application and selected solver dependencies. Close PrePoMax. Keep your engineering data outside the application and setup folders.
2. Download the EXE. Compare `Get-FileHash .\PrePoMax_HighSpeed_Patch.exe -Algorithm SHA256` in PowerShell with the published checksum. The executable is unsigned. Follow your system's software policy. You can inspect and build the installer from source below.
3. Double-click the EXE and choose the folder that contains PrePoMax.exe. Check the detected CPU, RAM and GPU. Use the default private workspace or a short, writable local path outside the application, for example `D:\CCX-Patch`. Keep the workspace private and use a fresh path for a different installation.
4. Review **Prerequisites & terms**. On a V100 machine, leave **Include V100 support** selected to install both solvers. Clear it for a CPU-only build. Allow downloads and select **Apply patch and test**. The first run downloads build inputs, compiles locally and runs a nonlinear cantilever test. Allow several minutes. Microsoft setup may prompt separately.
5. A successful test enables **Launch CPU** and, where installed, **Launch V100**. Use these buttons each time you want the optimized profiles. Opening your original PrePoMax still runs the original setup. Check the solver and thread count in existing jobs, which can override the defaults. Save projects and results outside the workspace.

![The setup window with example paths and a detected Tesla V100](Setup.png)

## Requirements and downloads

- Windows x64 with .NET Framework 4.8 and Internet access on the first run. File checks require the tested 3.0.0 distribution. Use a workspace path up to 88 characters. Avoid percent signs, exclamation marks and semicolons. Allow at least 4 GiB for CPU setup or 12 GiB with V100, plus space for the application copy, Microsoft tools, results and any retained runs. A free disk check does not guarantee enough RAM for a particular analysis.
- Visual Studio 2022 x64 C++ tools (v143) and a Windows SDK. If the compiler is missing, interactive setup offers to run Microsoft's Build Tools installer with a separate confirmation. It can require several GB, administrator approval or a restart. If prompted, restart and run Apply again. If only the SDK is missing, use Visual Studio Installer to add it. Review [Microsoft's terms](https://visualstudio.microsoft.com/license-terms/) first.
- Setup acquires the [v1.1.0 source kit](https://github.com/rx7love62-ai/calculix-prepomax-cpu-v100/releases/tag/v1.1.0), [CalculiX 2.22](https://www.dhondt.de/), private Python 3.14.10, NumPy and MSYS2 UCRT64 packages. The CPU build downloaded about 153 MiB with Microsoft tools already installed. These private tools do not require system-wide Python or MSYS2. Setup checks SHA-256 values from [lock.json](lock.json) and the pinned kit. A missing or changed upstream download can stop the build.
- **V100 only** requires a compatible NVIDIA driver and a V100 visible to nvidia-smi. Setup uses a local CUDA Toolkit 12.9 when available, otherwise it attempts to stage selected CUDA 12.9 components privately. It also downloads cuDSS 1.0.0.35. Allow about 2 GB for NVIDIA downloads without CUDA. Other GPUs have no accelerated profile here. The installer leaves drivers alone.
- Release testing used VS 2022, a Windows SDK and CUDA 12.9 already installed. Automatic acquisition of a missing Microsoft workload and a full installation with CUDA absent still need independent clean-machine testing. Driver, network, permissions and hardware differences can affect setup.

## Check speed and agreement on your own PC

**Open report** displays the latest test in the current session. To repeat a comparison, open the same workspace, allow verified downloads, choose a model and press **Run benchmark**. The cache is reused. Choose the V100 option to include all three runs. Each selection uses one identical input deck per mode.

| Choice | Model | Use |
|---|---|---|
| Flexure | Nonlinear tetrahedral cantilever | Short automatic installation check |
| Plate | Tetrahedral plate with a square opening | Second small test |
| Flange | Ribbed hexahedral flange | Larger CPU and GPU comparison |
| Beam | Slotted curved hexahedral beam | Larger geometry |
| Contact | Opening contact | Longer nonlinear comparison |

The reference is the stock PARDISO executable shipped with PrePoMax 3.0.0. The times include solver startup, input, assembly, solution, internal retries and output. Setup, independent checks, meshing and the GUI are excluded. Each solver runs once in the order shown. The benchmark asks for 16 OpenMP and MKL threads and one OpenBLAS thread. A solver may adjust its thread count. The private application profiles set the recognized factory one-thread default to at most 16 logical processors for new jobs.

A ratio above 1 means faster. A slower result remains visible. Repeat under similar load and compare medians before making a performance claim. GPU initialization can dominate a short run. The report includes host information, time changes, solver logs, convergence history and field comparisons. It requires successful verified solves, backward error at most 1e-9, and evidence of GPU execution for a V100 pass. At printed precision, the maximum absolute difference per field or table group must be within 1e-5 of its reference peak or an absolute floor, whichever is greater. The floor is 1e-10 except for FRD FORC and ERROR, which use 1e-8. A pass covers the tested inputs and outputs only. Validate your own models before relying on the results.

## Local files and recovery

- The default workspace is `%LOCALAPPDATA%\CCX-Patch\1.2`. Each session has its own folder under `runs`. See `setup.log`, `report\report.html`, `report\summary.txt` and the per-solver logs and JSON files. The installer does not upload models or results. Logs may contain local paths.
- A failed build or failed installation test leaves the last verified setup selected. Check the first error in the new log. If a checksum fails, verify the source and move the affected cached file aside before retrying. Do not disable verification. Keep the v1.1.0 release available for rebuilds.
- To revert, close the optimized copy and launch the original application. To reclaim space, first save your own files elsewhere and close all related processes. The private workspace holds generated copies, cached packages and reports. The selected paths are saved in `%LOCALAPPDATA%\CCX-Patch\paths.txt`. Removing the workspace does not uninstall Microsoft tools.
- Setup uses private solver profiles with session-only settings. It preserves the original settings. The independent program has no official endorsement or warranty.

## Build and audit

Run `build.cmd` from a Windows x64 checkout with the .NET Framework 4.x C# compiler. It creates the installer from Engine.cs and SetupForm.cs and embeds setup.py, bench.py, base.json, lock.json and Info.txt. The source ZIP includes these files and the GPL text. C# compiler output can differ across builds. The installer contains no compiled CalculiX solver, PrePoMax files, third-party SDKs or complete upstream source trees.

The installer code is licensed under [GPL-2.0-only](../source/cpu/licenses/GPL-2.0.txt). See [licenses and attribution](../LICENSE.md) and [third-party terms](Info.txt). Keep locally reconstructed sources, binaries and SDK files private unless you have appropriate distribution rights. Review the terms for your intended use before downloading or building.
