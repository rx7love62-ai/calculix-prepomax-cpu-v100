@echo off
setlocal EnableExtensions DisableDelayedExpansion
if "%~1"=="" exit /b 2
if not defined CUDA_PATH_V12_9 exit /b 2
if not defined CUDSS_ROOT exit /b 2
set "OUT=%~f1"
set "SRC=%~dp0"
set "CU=%CUDA_PATH_V12_9%"
set "SDK=%CUDSS_ROOT%"
if not exist "%SDK%\lib\cudss.lib" exit /b 2
if not exist "%SDK%\include\cudss.h" exit /b 2
if not exist "%CU%\bin\nvcc.exe" exit /b 2
if not exist "%OUT%" mkdir "%OUT%"
cd /d "%OUT%" || exit /b 2
set "TEMP=%OUT%"
set "TMP=%OUT%"
if not defined VC_ENV set "VC_ENV=%ProgramFiles(x86)%\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
call "%VC_ENV%" >nul
if errorlevel 1 exit /b 2
echo Building solver launchers...
cl /nologo /std:c++17 /I"%CU%\include" /EHsc /O2 /MT /W4 /WX /utf-8 "%SRC%certification\source\ccx_auto.cpp" /Fo:ccx_auto.obj /Fe:CCX_Auto.exe bcrypt.lib /link /INCREMENTAL:NO
if errorlevel 1 exit /b 3
cl /nologo /std:c++17 /I"%CU%\include" /EHsc /O2 /MT /W4 /WX /utf-8 "%SRC%certification\source\v100_launcher.cpp" /Fo:v100_launcher.obj /Fe:CCX_V100.exe bcrypt.lib /link /INCREMENTAL:NO
if errorlevel 1 exit /b 4
echo Building solver dispatch and iterative solver...
cl /nologo /std:c++17 /O2 /EHsc /MD /LD /utf-8 /Fo:bridge.obj "%SRC%gpu\bridge.cpp" /link /OUT:ccxgpu.dll /IMPLIB:dispatch.lib
if errorlevel 1 exit /b 5
"%CU%\bin\nvcc.exe" -std=c++17 -O2 -arch=sm_70 --cudart shared --fmad=false -Xcompiler /LD,/MD,/EHsc,/openmp,/fp:precise,/utf-8 "%SRC%gpu\iterative.cu" -o ccxgpu_fp64_iterative.dll -lcusparse -lcublas
if errorlevel 1 exit /b 6
echo Building matrix solver...
for %%F in (residual fgmres) do (
 "%CU%\bin\nvcc.exe" -std=c++17 -O2 -arch=sm_70 -Xcompiler /MD -c "%SRC%direct\%%F.cu" -o %%F.obj
 if errorlevel 1 exit /b 7
)
cl /nologo /std:c++17 /EHsc /O2 /LD /MD /W4 /D_CRT_SECURE_NO_WARNINGS /I"%CU%\include" /I"%SDK%\include" "%SRC%direct\ccxgpu.cpp" residual.obj fgmres.obj /Fo:ccxgpu.obj /link /OUT:ccxgpu_inherited.dll /IMPLIB:ccxgpu.lib /LIBPATH:"%CU%\lib\x64" /LIBPATH:"%SDK%\lib" cudart.lib cudss.lib cublas.lib
if errorlevel 1 exit /b 8
echo Building element assembly...
"%CU%\bin\nvcc.exe" -O2 -std=c++17 -arch=sm_70 --fmad=false --prec-div=true --prec-sqrt=true --cudart shared -Xcompiler /MD -Xcompiler /fp:strict -shared "%SRC%assembly\elements.cu" -o ccxelements.dll
if errorlevel 1 exit /b 9
echo Building contact solver...
"%CU%\bin\nvcc.exe" -std=c++17 -O2 -gencode=arch=compute_70,code=sm_70 --fmad=false --ftz=false --prec-div=true --prec-sqrt=true -Xcompiler /MD -Xcompiler /fp:strict -shared --cudart shared "%SRC%contact\ccx_contact_gpu_stream.cu" -o ccxcontact.dll
if errorlevel 1 exit /b 10
exit /b 0
