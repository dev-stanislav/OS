@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
title MiniOS - Set up Wine
set "PATH=C:\msys64\ucrt64\bin;C:\msys64\mingw64\bin;%ProgramFiles%\qemu;%PATH%"
where.exe /q python.exe
if errorlevel 1 (
  echo Python 3 is required to set up Wine.
  goto :error
)
where.exe /q qemu-system-x86_64.exe
if errorlevel 1 (
  echo QEMU for x86_64 is required.
  goto :error
)
echo This installs Wine for 32-bit and 64-bit Windows apps in a separate VM.
echo Allow several minutes, 8 GB free and internet access during setup.
echo Installed programs stay on the virtual drive in images\winevm\library.qcow2.
python.exe -I -B -X utf8 "tools\winekit.py"
if errorlevel 1 goto :error
pause
exit /b 0

:error
pause
exit /b 1
