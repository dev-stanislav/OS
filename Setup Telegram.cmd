@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
title MiniOS - Set up Telegram Desktop
set "PATH=C:\msys64\ucrt64\bin;C:\msys64\mingw64\bin;%ProgramFiles%\qemu;%PATH%"
where.exe /q python.exe
if errorlevel 1 (
  echo Python 3 is required to set up Telegram Desktop.
  goto :error
)
where.exe /q qemu-system-x86_64.exe
if errorlevel 1 (
  echo QEMU for x86_64 is required.
  goto :error
)
echo This downloads the optional Linux client and builds a read-only image.
echo Leave about 2 GB free on disk. The Windows Telegram profile is separate.
python.exe -I -B -X utf8 "tools\desktopkit.py"
if errorlevel 1 goto :error
pause
exit /b 0

:error
pause
exit /b 1
