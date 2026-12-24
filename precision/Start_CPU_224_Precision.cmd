@echo off
setlocal
cd /d "%~dp0PrePoMax" || exit /b 2
if not exist "ccx224-cpu.bin" goto missing
if not exist "SolverCPU\CCX_CPU.exe" goto missing
if not exist "SolverCPU\ccx_cpu.dll" goto missing
set "OMP_NUM_THREADS=16"
set "MKL_NUM_THREADS=16"
set "OPENBLAS_NUM_THREADS=1"
set "CUDA_VISIBLE_DEVICES=-1"
set "PASTIX_GPU=0"
set "CCX_GPU_MODE=cpu"
set "CCX_CPU_GLOBAL=on"
set "CCX_CPU_ADAPTIVE=auto"
set "CCX_CPU_CONTACT_TRIAL=off"
set "CCX_CPU_BLOCK_FP64=off"
set "CCX_CPU_PRECISION=auto"
set "CCX_CPU_WALL=auto"
set "app=PrePoMax.exe"
if /i "%~1"=="--script" set "app=PrePoMax.com"
"%CD%\%app%" --settings "%CD%\ccx224-cpu.bin" --noSettingsSave %*
exit /b %errorlevel%
:missing
echo Incomplete local CPU edition. Keep the PrePoMax folder beside this launcher.
pause
exit /b 2
