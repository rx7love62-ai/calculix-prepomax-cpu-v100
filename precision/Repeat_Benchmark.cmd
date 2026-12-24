@echo off
setlocal
cd /d "%~dp0" || exit /b 1
set "RUN=repeat-%RANDOM%-%RANDOM%"
"py\python.exe" -I -B -u -X utf8 "src\precision\compare.py" --exe "PrePoMax\SolverCPU\CCX_CPU.exe" --out "%RUN%" --repeats 3
set "rc=%errorlevel%"
echo Results in "%CD%\%RUN%"
if not defined CCX224_BATCH pause
exit /b %rc%
