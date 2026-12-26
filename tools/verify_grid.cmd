@echo off
setlocal
cd /d "%~dp0.."
if not defined OPENCV_DIR set "OPENCV_DIR=D:\opencv\build"
if not exist "%OPENCV_DIR%\include" exit /b 2
set "VER=490"
if exist "%OPENCV_DIR%\x64\vc16\lib\opencv_world4120.lib" set "VER=4120"
set "PATH=%OPENCV_DIR%\x64\vc16\bin;%PATH%"
if not exist x64\verify mkdir x64\verify
cl /nologo /utf-8 /EHsc /MD /std:c++17 /Isrc /I"%OPENCV_DIR%\include" tools\verify_grid.cpp src\GazeCalibrator.cpp src\GazeSelector.cpp src\PasswordGate.cpp /Fox64\verify\ /Fex64\verify\verify.exe "%OPENCV_DIR%\x64\vc16\lib\opencv_world%VER%.lib" || exit /b 1
x64\verify\verify.exe %*
exit /b %errorlevel%
