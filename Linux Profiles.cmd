@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
title MiniOS - Linux profiles
set "PATH=%PATH%;C:\msys64\ucrt64\bin;C:\msys64\mingw64\bin;%ProgramFiles%\qemu"
where.exe /q python.exe
if errorlevel 1 (
  echo Python 3 with Tk is required.
  goto :error
)
echo The first setup may download Linux packages. No existing accounts are imported.
python.exe -I -B -X utf8 "tools\linuxprofiles.py"
if errorlevel 1 goto :error
exit /b 0

:error
pause
exit /b 1
