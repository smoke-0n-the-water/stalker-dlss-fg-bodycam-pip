@echo off
REM For NVIDIA (any), Intel, and everyone who does not want DLSS 5.
REM Runs "Installer files\install.ps1". Both are plain text: read them in
REM Notepad first if you like. -ExecutionPolicy Bypass applies ONLY to this run.
title GAMMA v0.8.1-hotfix installer
if not exist "%~dp0Installer files\install.ps1" (echo Extract the whole zip first, then run this again.& pause & exit /b 1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Installer files\install.ps1"
if errorlevel 1 pause
