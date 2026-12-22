@echo off
setlocal
cd /d "%~dp0" || exit /b 1
"%SystemRoot%\Microsoft.NET\Framework64\v4.0.30319\csc.exe" /nologo /target:winexe /platform:x64 /optimize+ /codepage:65001 /out:PrePoMax_HighSpeed_Patch.exe /reference:System.Management.dll /reference:System.Web.Extensions.dll /reference:System.IO.Compression.FileSystem.dll /resource:base.json,base.json /resource:setup.py,setup.py /resource:bench.py,bench.py /resource:Info.txt,Info.txt /resource:lock.json,lock.json Engine.cs SetupForm.cs
exit /b %errorlevel%
