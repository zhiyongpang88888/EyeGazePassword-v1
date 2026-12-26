@echo off
cd /d "%~dp0"
if not exist env\Scripts\python.exe call Setup.cmd
if errorlevel 1 exit /b 1
env\Scripts\python.exe horizontal_v2.py
if errorlevel 1 pause
