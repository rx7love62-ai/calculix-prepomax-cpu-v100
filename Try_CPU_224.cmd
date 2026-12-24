@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "KIT=%~dp0"
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
set "GUESS=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if /i "%VSCMD_ARG_TGT_ARCH%"=="x64" goto ready
if not exist "%GUESS%" goto novs
set "VSPATH="
pushd "%ProgramFiles(x86)%\Microsoft Visual Studio\Installer" || goto novs
for /f "usebackq delims=" %%i in (`vswhere.exe -latest -version "[17.0,18.0)" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
if not defined VSPATH for /f "usebackq delims=" %%i in (`vswhere.exe -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
popd
if not defined VSPATH goto novs
call "%VSPATH%\VC\Auxiliary\Build\vcvars64.bat"
if errorlevel 1 goto novs
:ready
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
if not defined CCX224_OUT for %%i in ("%KIT%..\CCX224-%RANDOM%-%RANDOM%") do set "CCX224_OUT=%%~fi"
if exist "%CCX224_OUT%" goto exists
mkdir "%CCX224_OUT%" || goto failed
cd /d "%CCX224_OUT%" || goto failed
echo Work folder "%CD%"
set "TEMP=%CD%"
set "TMP=%CD%"
cl.exe /nologo /std:c17 /W4 /WX /fp:precise /O2 /MT /utf-8 /Foselector.obj /Feselector.exe "%KIT%selector_test.c"
if errorlevel 1 goto failed
selector.exe
if errorlevel 1 goto failed
if /i "%~1"=="--test" goto success
if not "%~1"=="" set "CCX224_APP=%~f1"
echo.
echo CalculiX 2.24 CPU preview. Only use a clean PrePoMax 3.0.0 folder.
echo This creates a local copy and checks the inputs. Keep the build private.
echo Missing packages will download from python.org, dhondt.de and MSYS2.
echo Review LICENSE.md and the sources first. No system install is performed.
if defined CCX224_APP goto selected
echo Choose the folder containing PrePoMax.exe or cancel to quit.
"%PS%" -NoProfile -STA -Command "Add-Type -AssemblyName System.Windows.Forms; $d=New-Object System.Windows.Forms.FolderBrowserDialog; $d.Description='Select a clean PrePoMax 3.0.0 folder'; $d.ShowNewFolderButton=$false; if($d.ShowDialog() -eq 'OK'){[IO.File]::WriteAllText((Join-Path (Get-Location) 'selected.txt'),$d.SelectedPath,[Console]::InputEncoding)}"
if not exist selected.txt goto failed
set /p "CCX224_APP=" <selected.txt
if not defined CCX224_APP goto failed
:selected
if not exist "%CCX224_APP%\PrePoMax.exe" goto noapp
if not defined CCX224_CACHE set "CCX224_CACHE=%LOCALAPPDATA%\CCX224-Preview\cache"
echo Preparing verified private Python runtime...
"%PS%" -NoProfile -Command "$ErrorActionPreference='Stop'; $ProgressPreference='SilentlyContinue'; $dir=[IO.Directory]::CreateDirectory($env:CCX224_CACHE); $file='python-3.14.10-embed-amd64.zip'; $zip=Join-Path $dir.FullName $file; $new=!(Test-Path -LiteralPath $zip); $src=$zip; if($new){$src=Join-Path (Get-Location) $file; Invoke-WebRequest ('https://www.python.org/ftp/python/3.14.10/'+$file) -UseBasicParsing -OutFile $src}; if((Get-FileHash -Algorithm SHA256 -LiteralPath $src).Hash -ne '90905e64a840557d8c1bc4f5b74db3d7ee85e3ffb217611cac1c7813acea4159'){throw 'Python ZIP SHA-256 mismatch'}; if($new){[IO.File]::Copy($src,$zip)}; Add-Type -AssemblyName System.IO.Compression.FileSystem; [IO.Compression.ZipFile]::ExtractToDirectory($src,(Join-Path (Get-Location) 'py'))"
if errorlevel 1 goto failed
"py\python.exe" -I -B -u -X utf8 "%KIT%precision\try_cpu.py"
if errorlevel 1 goto failed
echo Run Start_CPU_224_Precision.cmd in "%CD%" to open your copy.
:success
echo PASS. Work folder "%CD%"
if not defined CCX224_BATCH pause
exit /b 0
:novs
echo Install Visual Studio 2022 Build Tools with Desktop development with C++ and a Windows SDK. See README.md.
goto failed
:noapp
echo Select the directory containing PrePoMax.exe.
goto failed
:exists
echo Choose a NEW output directory outside the kit and application.
:failed
echo STOP. See the first error above and precision\README.md.
if not defined CCX224_BATCH pause
exit /b 1
