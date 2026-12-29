@echo off
setlocal EnableExtensions DisableDelayedExpansion
rem Preserve quoted names, including spaces and shell metacharacters.
set "MINIOS_DROP_COUNT=0"
:collect
if "%~1"=="" goto :start
set /a MINIOS_DROP_COUNT+=1 >nul
set "MINIOS_DROP_%MINIOS_DROP_COUNT%=%~f1"
shift /1
goto :collect
:start
cd /d "%~dp0" || exit /b 1
set "PYTHONUTF8=1"
title MiniOS - Import EXE, MSI, game folder or ZIP
where.exe /q python.exe
if errorlevel 1 set "PATH=C:\msys64\ucrt64\bin;%PATH%"
where.exe /q python.exe
if errorlevel 1 (
  echo Python 3 is required to copy files to MiniOS.
  goto :error
)
if not exist "images\luma.img" (
  echo Start MiniOS once and shut it down before importing an EXE.
  goto :error
)
python.exe -I -B -X utf8 "tools\importexe.py" --from-drop %MINIOS_DROP_COUNT%
if errorlevel 1 goto :error
pause
exit /b 0

:error
pause
exit /b 1
