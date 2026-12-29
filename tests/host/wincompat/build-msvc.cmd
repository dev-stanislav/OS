@echo off
setlocal
rem From an x86 or x64 Visual Studio Developer Command Prompt.
cd /d "%~dp0..\..\.." || exit /b 1
set "ARCH=%VSCMD_ARG_TGT_ARCH%"
if "%ARCH%"=="x64" goto :build
if "%ARCH%"=="x86" goto :build
echo Select an x86 or x64 Visual Studio Developer Command Prompt.
exit /b 1
:build
set "DEST=build\host\wincompat\msvc-%ARCH%"
set "SRC=tests\host\wincompat"
if not exist "%DEST%" mkdir "%DEST%" || exit /b 1
rc.exe /nologo /fo "%DEST%\packing.res" "%SRC%\packing.rc" || exit /b 1
cl.exe /nologo /MD /O2 /utf-8 /D_CRT_SECURE_NO_WARNINGS /Fo"%DEST%\standard.obj" /Fe"%DEST%\standard.exe" "%SRC%\standard.c" || exit /b 1
cl.exe /nologo /MD /O2 /utf-8 /DGUI /Fo"%DEST%\standard-gui.obj" /Fe"%DEST%\standard-gui.exe" "%SRC%\standard.c" user32.lib /link /subsystem:windows || exit /b 1
cl.exe /nologo /MD /O2 /utf-8 /Fo"%DEST%\packing.obj" /Fe"%DEST%\Packing.exe" "%SRC%\packing.c" "%DEST%\packing.res" user32.lib /link /subsystem:windows || exit /b 1
cl.exe /nologo /MD /O2 /utf-8 /Fo"%DEST%\display.obj" /Fe"%DEST%\Display.exe" "%SRC%\display.c" ^
  user32.lib gdi32.lib ddraw.lib dxguid.lib /link /subsystem:windows || exit /b 1
exit /b 0
