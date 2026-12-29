@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
if /i "%~1"=="--check" (
  call "Start MiniOS.cmd" --3d --check
) else if /i "%~1"=="--tcg" (
  call "Start MiniOS.cmd" --3d --tcg
) else (
  call "Start MiniOS.cmd" --3d
)
exit /b %ERRORLEVEL%
