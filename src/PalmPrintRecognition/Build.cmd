@echo off
setlocal
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
pushd "%~dp0" || exit /b 1
powershell.exe -NoProfile -ExecutionPolicy Bypass -File ".\scripts\build-v143.ps1" -Configuration Both
set "RC=%ERRORLEVEL%"
if "%RC%"=="0" echo Build complete. Use Run.cmd to start the Release application.
if not "%RC%"=="0" echo Build failed. Check the first error above and README.md.
popd
if /i not "%~1"=="--batch" pause
exit /b %RC%
