@echo off
setlocal EnableExtensions DisableDelayedExpansion
title MiniOS - Codex Projects
set "SOURCE=%~f1"
if not "%~2"=="" (
  echo Drop a single project folder.
  goto :error
)
cd /d "%~dp0" || exit /b 1
where.exe /q python.exe
if errorlevel 1 set "PATH=C:\msys64\ucrt64\bin;%PATH%"
where.exe /q python.exe
if errorlevel 1 (
  echo Python 3 is required for Codex Projects.
  goto :error
)
if not defined SOURCE goto :choose
python.exe -I -B -X utf8 "tools\codexprojects.py" --import "%SOURCE%"
if errorlevel 1 goto :error
pause
exit /b 0

:choose
python.exe -I -B -X utf8 "tools\codexprojects.py"
if errorlevel 1 goto :error
exit /b 0

:error
pause
exit /b 1
