@echo off
cd /d "%~dp0"
if not exist env\Scripts\python.exe python -m venv env
if errorlevel 1 goto fail
env\Scripts\python.exe -m pip install -r requirements.txt
if errorlevel 1 goto fail
env\Scripts\python.exe check.py
if errorlevel 1 goto fail
echo Setup OK. Run Horizontal2.cmd
pause
exit /b 0
:fail
echo Setup failed. Use Python 3.11 x64 and an English path.
pause
exit /b 1
