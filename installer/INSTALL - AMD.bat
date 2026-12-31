@echo off
REM For AMD Radeon: FSR upscaling and FSR frame gen, no NVIDIA files used.
REM DLSS 5 on AMD is the separate AMD Pack (see READ ME FIRST).
REM Runs "Installer files\install.ps1". Both are plain text: read them in
REM Notepad first if you like. -ExecutionPolicy Bypass applies ONLY to this run.
title GAMMA v0.8.1-hotfix installer (AMD)
if not exist "%~dp0Installer files\install.ps1" (echo Extract the whole zip first, then run this again.& pause & exit /b 1)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0Installer files\install.ps1" -Amd
if errorlevel 1 pause
