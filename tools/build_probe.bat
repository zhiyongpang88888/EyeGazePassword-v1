@echo off
setlocal
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 ( echo vcvars failed & exit /b 1 )
set OPENCV=D:\opencv\build
set SDK=D:\Windows Kits\10
set SDKV=10.0.26100.0
set INCLUDE=%INCLUDE%;%SDK%\Include\%SDKV%\ucrt;%SDK%\Include\%SDKV%\um;%SDK%\Include\%SDKV%\shared
set LIB=%LIB%;%SDK%\Lib\%SDKV%\ucrt\x64;%SDK%\Lib\%SDKV%\um\x64
if not exist "%~dp0probe_build" mkdir "%~dp0probe_build"
rem debug build must define _DEBUG to match opencv_world490d.lib mangling
cl /nologo /EHsc /utf-8 /MDd /D_DEBUG /D_CRT_SECURE_NO_WARNINGS ^
   /I"%OPENCV%\include" ^
   "%~dp0probe.cpp" "%~dp0..\src\GazeTracker.cpp" ^
   /Fe:"%~dp0probe.exe" /Fo:"%~dp0probe_build\\" ^
   /link /LIBPATH:"%OPENCV%\x64\vc16\lib" opencv_world490d.lib
if errorlevel 1 exit /b 1
copy /y "%OPENCV%\x64\vc16\bin\opencv_world490d.dll" "%~dp0" >nul
endlocal
