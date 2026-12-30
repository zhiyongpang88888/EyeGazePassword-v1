@echo off
rem Build the offline self-test (PasswordGate + BlinkDetector, no OpenCV needed).
rem It auto-detects an installed Visual Studio via vswhere.
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" ( echo vswhere not found & exit /b 1 )
set "VSDIR="
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -property installationPath`) do set "VSDIR=%%i"
if "%VSDIR%"=="" ( echo Visual Studio not found & exit /b 1 )
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 ( echo vcvars failed & exit /b 1 )
cd /d "%~dp0"
cl /nologo /EHsc /MD /std:c++17 /utf-8 /W3 selftest.cpp ..\src\PasswordGate.cpp ..\src\AppConfig.cpp /Fe:selftest.exe
exit /b %errorlevel%
