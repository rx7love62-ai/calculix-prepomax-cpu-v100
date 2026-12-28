@echo off
setlocal EnableExtensions DisableDelayedExpansion
set "CCX_KIT=%~dp0"
set "PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
if not defined CCX224_CACHE set "CCX224_CACHE=%LOCALAPPDATA%\CCX224-Auto\cache"
set "CCX_BOOT=%CCX224_CACHE%\bootstrap\python-%RANDOM%-%RANDOM%"
rem SPDX-License-Identifier: GPL-2.0-only
"%PS%" -NoProfile -Command "$ErrorActionPreference='Stop'; $ProgressPreference='SilentlyContinue'; function sha256($p) { $h=[Security.Cryptography.SHA256]::Create(); $r=[IO.File]::OpenRead($p); try { [BitConverter]::ToString($h.ComputeHash($r)).Replace('-','') } finally { $r.Dispose(); $h.Dispose() } }; $cache=[IO.Directory]::CreateDirectory($env:CCX224_CACHE); $name='python-3.14.10-embed-amd64.zip'; $zip=Join-Path $cache.FullName $name; $source=$zip; if(!(Test-Path -LiteralPath $zip)){ $source=Join-Path $cache.FullName ([Guid]::NewGuid().ToString()+'.part'); try { Invoke-WebRequest ('https://www.python.org/ftp/python/3.14.10/'+$name) -UseBasicParsing -OutFile $source; if((sha256 $source) -ne '90905e64a840557d8c1bc4f5b74db3d7ee85e3ffb217611cac1c7813acea4159'){ throw 'Python ZIP SHA-256 mismatch' }; if(!(Test-Path -LiteralPath $zip)){ [IO.File]::Copy($source,$zip) } } finally { if(Test-Path -LiteralPath $source){[IO.File]::Delete($source)} } }; if((sha256 $zip) -ne '90905e64a840557d8c1bc4f5b74db3d7ee85e3ffb217611cac1c7813acea4159'){ throw 'Python ZIP SHA-256 mismatch' }; Add-Type -AssemblyName System.IO.Compression.FileSystem; [IO.Compression.ZipFile]::ExtractToDirectory($zip,$env:CCX_BOOT)"
if errorlevel 1 goto failure
if /i "%~1"=="--benchmark" goto benchmark
"%CCX_BOOT%\python.exe" -I -B -u -X utf8 "%CCX_KIT%tools\setup.py" %*
if errorlevel 1 goto failure
if not defined CCX224_BATCH pause
exit /b 0
:benchmark
"%CCX_BOOT%\python.exe" -I -B -u -X utf8 "%CCX_KIT%tools\reproduce.py" %*
if errorlevel 1 goto failure
if not defined CCX224_BATCH pause
exit /b 0
:failure
echo Setup did not complete. Check the error above.
if not defined CCX224_BATCH pause
exit /b 1

