@echo off
setlocal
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
set "PATH=%SystemRoot%\System32;%SystemRoot%"
set "QT_PLUGIN_PATH="
set "QT_QPA_PLATFORM_PLUGIN_PATH="
set "QT_QPA_PLATFORM=windows"
set "PALMPRINT_DATA_DIR=%CD%\data"
set "TEMP=%CD%\data\temp"
set "TMP=%TEMP%"
if not exist "%TEMP%\" mkdir "%TEMP%"
if not exist "%TEMP%\" (
  echo Please extract to a writable directory.
  pause
  exit /b 1
)
start "" /wait "%CD%\PalmPrintRecognition.exe"
set "RC=%ERRORLEVEL%"
popd
if not "%RC%"=="0" (
  echo Startup failed. Run SelfTest.cmd in the extracted directory.
  pause
)
exit /b %RC%
