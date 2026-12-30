@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
title MiniOS - Set up Steam
set "PATH=C:\msys64\ucrt64\bin;C:\msys64\mingw64\bin;%ProgramFiles%\qemu;%PATH%"
where.exe /q python.exe
if errorlevel 1 (
  echo Python 3 is required to set up Steam.
  goto :error
)
where.exe /q qemu-system-x86_64.exe
if errorlevel 1 (
  echo QEMU for x86_64 is required.
  goto :error
)
echo This installs Ubuntu and the Valve Steam launcher inside a separate VM.
echo Allow several minutes and 12 GB free for setup and the first Steam update.
echo Steam data stays in images\steamvm\library.qcow2, separate from Windows.
python.exe -I -B -X utf8 "tools\steamkit.py"
if errorlevel 1 goto :error
pause
exit /b 0

:error
pause
exit /b 1
