@echo off
setlocal
set "PSModulePath=%SystemRoot%\System32\WindowsPowerShell\v1.0\Modules"
pushd "%~dp0" || exit /b 1
if not exist "PalmPrintRecognition.exe" (
  if exist "..\Build.cmd" (
    echo Source package: this portable folder contains packaging templates only.
    echo Go up one folder. Run Build.cmd first, then Run.cmd.
  ) else (
    echo PalmPrintRecognition.exe is missing. Extract all files from PalmPrint-Portable.zip.
  )
  echo For the ready-to-run app, use Start.cmd beside PalmPrintRecognition.exe.
  popd
  if /i not "%~1"=="--batch" pause
  exit /b 2
)
set "PATH=%SystemRoot%\System32;%SystemRoot%;%SystemRoot%\System32\WindowsPowerShell\v1.0"
set "TEMP=%CD%\test-temp"
set "TMP=%TEMP%"
if not exist "%TEMP%\" mkdir "%TEMP%"
if not exist "%TEMP%\" exit /b 1
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File ".\scripts\self-test.ps1"
set "RC=%ERRORLEVEL%"
if not "%RC%"=="0" echo FAIL: self-test returned %RC%. See messages above.
popd
if /i not "%~1"=="--batch" pause
exit /b %RC%
