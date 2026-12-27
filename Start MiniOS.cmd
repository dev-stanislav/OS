@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
title MiniOS - Luma
set "PATH=C:\msys64\ucrt64\bin;C:\msys64\mingw64\bin;%ProgramFiles%\qemu;%PATH%"
set "EMU="
for %%Q in (qemu-system-i386.exe qemu-system-x86_64.exe) do if not defined EMU set "EMU=%%~$PATH:Q"
if not defined EMU (
  echo Cannot find QEMU. Install qemu-system-i386 or qemu-system-x86_64 and add it to PATH.
  goto :error
)
if not exist "build\i686-release\kernel" goto :build
if not exist "images\luma.img" goto :build
goto :launch

:build
if /i "%~1"=="--check" goto :error
if not exist "Makefile" (
  echo Extract the entire MiniOS archive, including build and images.
  goto :error
)
if not exist "C:\msys64\usr\bin\bash.exe" (
  echo Build MiniOS first. See docs\LUMA.md.
  goto :error
)
set "MSYSTEM=UCRT64"
set "PATH=C:\msys64\ucrt64\bin;C:\msys64\usr\bin;%PATH%"
"C:\msys64\usr\bin\bash.exe" -c "make -j4 MODE=release disk DISK=images/luma.img"
if errorlevel 1 goto :error

:launch
set "OPTIONS=-m 768 -vga std -rtc base=utc -usb -device usb-tablet -netdev user,id=net0 -device e1000,netdev=net0 -audiodev none,id=audio0 -device ac97,audiodev=audio0 -kernel build/i686-release/kernel -drive file=images/luma.img,format=raw,if=ide,cache=writeback"
if /i "%~1"=="--check" goto :check
echo Starting MiniOS. Shut down from the top left menu to save your work.
"%EMU%" %OPTIONS% -name "MiniOS - Luma" -append "root=auto" -display gtk,zoom-to-fit=on -serial none
if errorlevel 1 goto :error
exit /b 0

:check
"%EMU%" %OPTIONS% -append "root=auto console=ttyS0" -snapshot -display none -no-reboot -serial stdio -monitor none
exit /b %ERRORLEVEL%

:error
if /i not "%~1"=="--check" pause
exit /b 1
