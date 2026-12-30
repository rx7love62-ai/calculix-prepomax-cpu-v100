@echo off
setlocal EnableExtensions DisableDelayedExpansion
if "%~1"=="" exit /b 2
if not defined CUDA_PATH_V12_9 exit /b 2
if not defined CUDSS_ROOT exit /b 2
if not defined GPU_TARGETS exit /b 2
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
if not errorlevel 0 exit /b 2
if errorlevel 1 exit /b 2
echo Building solver launchers...
cl /nologo /std:c++17 /I"%CU%\include" /EHsc /O2 /MT /W4 /WX /utf-8 "%SRC%certification\source\ccx_auto.cpp" /Fo:ccx_auto.obj /Fe:CCX_Auto.exe bcrypt.lib /link /INCREMENTAL:NO
if not errorlevel 0 exit /b 3
if errorlevel 1 exit /b 3
cl /nologo /std:c++17 /I"%CU%\include" /EHsc /O2 /MT /W4 /WX /utf-8 "%SRC%certification\source\v100_launcher.cpp" /Fo:v100_launcher.obj /Fe:CCX_GPU.exe bcrypt.lib /link /INCREMENTAL:NO
if not errorlevel 0 exit /b 4
if errorlevel 1 exit /b 4
rem Each CUDA unit contains its own device code. Link the host DLLs with MSVC.
echo Building solver dispatch and iterative solver...
cl /nologo /std:c++17 /O2 /EHsc /MD /LD /utf-8 /Fo:bridge.obj "%SRC%gpu\bridge.cpp" /link /OUT:ccxgpu.dll /IMPLIB:dispatch.lib
if not errorlevel 0 exit /b 5
if errorlevel 1 exit /b 5
"%CU%\bin\nvcc.exe" -std=c++17 -O2 %GPU_TARGETS% --cudart shared --fmad=false -Xcompiler /MD,/EHsc,/openmp,/fp:precise,/utf-8 "%SRC%gpu\iterative.cu" -c -o ccxgpu_fp64_iterative.obj
if errorlevel 1 exit /b 6
if not exist ccxgpu_fp64_iterative.obj exit /b 6
link /NOLOGO /DLL /INCREMENTAL:NO /OUT:ccxgpu_fp64_iterative.dll ccxgpu_fp64_iterative.obj /LIBPATH:"%CU%\lib\x64" cudart.lib cusparse.lib cublas.lib
if not errorlevel 0 exit /b 6
if errorlevel 1 exit /b 6
echo Building fp64 ...
for %%F in (residual fgmres) do (
 "%CU%\bin\nvcc.exe" -std=c++17 -O2 %GPU_TARGETS% -Xcompiler /MD -c "%SRC%fp64\%%F.cu" -o %%F.obj
 if not errorlevel 0 exit /b 7
 if errorlevel 1 exit /b 7
)
cl /nologo /std:c++17 /EHsc /O2 /LD /MD /W4 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%CU%\include" /I"%SDK%\include" "%SRC%fp64\ccxgpu.cpp" residual.obj fgmres.obj /Fo:ccxgpu.obj /link /OUT:ccxgpu_fp64.dll /IMPLIB:ccxgpu_fp64.lib /LIBPATH:"%CU%\lib\x64" /LIBPATH:"%SDK%\lib" cudart.lib cudss.lib cublas.lib
if not errorlevel 0 exit /b 8
if errorlevel 1 exit /b 8
echo Building ir ...
for %%F in (residual fgmres) do (
 "%CU%\bin\nvcc.exe" -std=c++17 -O2 %GPU_TARGETS% -Xcompiler /MD -c "%SRC%ir\%%F.cu" -o %%F.obj
 if not errorlevel 0 exit /b 7
 if errorlevel 1 exit /b 7
)
cl /nologo /std:c++17 /EHsc /O2 /LD /MD /W4 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%CU%\include" /I"%SDK%\include" "%SRC%ir\ccxgpu.cpp" residual.obj fgmres.obj /Fo:ccxgpu.obj /link /OUT:ccxgpu_inherited.dll /IMPLIB:ccxgpu_inherited.lib /LIBPATH:"%CU%\lib\x64" /LIBPATH:"%SDK%\lib" cudart.lib cudss.lib cublas.lib
if not errorlevel 0 exit /b 8
if errorlevel 1 exit /b 8
echo Building gmres ...
for %%F in (residual fgmres) do (
 "%CU%\bin\nvcc.exe" -std=c++17 -O2 %GPU_TARGETS% -Xcompiler /MD -c "%SRC%gmres\%%F.cu" -o %%F.obj
 if not errorlevel 0 exit /b 7
 if errorlevel 1 exit /b 7
)
cl /nologo /std:c++17 /EHsc /O2 /LD /MD /W4 /utf-8 /D_CRT_SECURE_NO_WARNINGS /I"%CU%\include" /I"%SDK%\include" "%SRC%gmres\ccxgpu.cpp" residual.obj fgmres.obj /Fo:ccxgpu.obj /link /OUT:ccxgpu_gmres.dll /IMPLIB:ccxgpu_gmres.lib /LIBPATH:"%CU%\lib\x64" /LIBPATH:"%SDK%\lib" cudart.lib cudss.lib cublas.lib
if not errorlevel 0 exit /b 8
if errorlevel 1 exit /b 8
echo Building element assembly...
"%CU%\bin\nvcc.exe" -O2 -std=c++17 %GPU_TARGETS% --fmad=false --prec-div=true --prec-sqrt=true --cudart shared -Xcompiler /MD -Xcompiler /fp:strict,/utf-8 "%SRC%assembly\elements.cu" -c -o ccxelements.obj
if errorlevel 1 exit /b 9
if not exist ccxelements.obj exit /b 9
link /NOLOGO /DLL /INCREMENTAL:NO /OUT:ccxelements.dll ccxelements.obj /LIBPATH:"%CU%\lib\x64" cudart.lib
if not errorlevel 0 exit /b 9
if errorlevel 1 exit /b 9
echo Building contact solver...
"%CU%\bin\nvcc.exe" -std=c++17 -O2 %GPU_TARGETS% --fmad=false --ftz=false --prec-div=true --prec-sqrt=true -Xcompiler /MD -Xcompiler /fp:strict,/utf-8 --cudart shared "%SRC%contact\ccx_contact_gpu_stream.cu" -c -o ccxcontact.obj
if errorlevel 1 exit /b 10
if not exist ccxcontact.obj exit /b 10
link /NOLOGO /DLL /INCREMENTAL:NO /OUT:ccxcontact.dll ccxcontact.obj /LIBPATH:"%CU%\lib\x64" cudart.lib
if not errorlevel 0 exit /b 10
if errorlevel 1 exit /b 10
for %%F in (CCX_Auto.exe CCX_GPU.exe ccxgpu.dll ccxgpu_fp64_iterative.dll ccxgpu_fp64.dll ccxgpu_inherited.dll ccxgpu_gmres.dll ccxelements.dll ccxcontact.dll) do if not exist "%%F" exit /b 11
exit /b 0
