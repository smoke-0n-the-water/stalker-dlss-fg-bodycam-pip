@echo off
REM Same as Standard plus DLSS 5 / Neural Rendering (OptiScaler F5 0.1.38).
REM RTX card + NVIDIA driver 616.56 or newer. Experimental, costs fps.
REM Runs "Installer files\install.ps1". Both are plain text: read them in
REM Notepad first if you like. -ExecutionPolicy Bypass applies ONLY to this run.
title GAMMA v0.8.1-hotfix installer + DLSS 5
if not exist "%~dp0Installer files\install.ps1" (echo Extract the whole zip first, then run this again.& pause & exit /b 1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Installer files\install.ps1" -Dlss5
if errorlevel 1 pause
