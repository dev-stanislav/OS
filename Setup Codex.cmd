@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
title MiniOS - Set up Codex CLI
where.exe /q python.exe
if errorlevel 1 set "PATH=C:\msys64\ucrt64\bin;%PATH%"
where.exe /q python.exe
if errorlevel 1 (
  echo Python 3 is required to set up Codex CLI.
  goto :error
)
echo This installs Codex CLI, Git, ripgrep, Python, TinyCC and Make inside a separate Linux VM.
echo Existing Codex workspace files will be preserved.
python.exe -I -B -X utf8 "tools\codexkit.py"
if errorlevel 1 goto :error
pause
exit /b 0

:error
pause
exit /b 1
