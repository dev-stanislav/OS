@echo off
setlocal EnableExtensions DisableDelayedExpansion
title MiniOS - Wine installation media
if not "%~2"=="" (
  echo Drop a single file or folder.
  goto :error
)
set "SOURCE=%~f1"
cd /d "%~dp0" || exit /b 1
where.exe /q python.exe
if errorlevel 1 (
  echo Python 3 is required.
  goto :error
)
if not defined SOURCE goto :choose
python.exe -I -B -X utf8 "tools\wineimport.py" -- "%SOURCE%"
goto :finish

:choose
python.exe -I -B -X utf8 "tools\wineimport.py"
:finish
if errorlevel 1 goto :error
pause
exit /b 0

:error
pause
exit /b 1
