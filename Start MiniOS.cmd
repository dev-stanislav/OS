@echo off
setlocal EnableExtensions DisableDelayedExpansion
cd /d "%~dp0" || exit /b 1
set "CHECK="
if /i "%~1"=="--check" set "CHECK=1"
if /i "%~2"=="--check" set "CHECK=1"
title MiniOS - Luma
set "PATH=C:\msys64\ucrt64\bin;C:\msys64\mingw64\bin;%ProgramFiles%\qemu;%PATH%"
set "EMU="
set "ACCEL=whpx:tcg"
if defined CHECK set "ACCEL=tcg"
if /i "%MINIOS_ACCEL%"=="tcg" set "ACCEL=tcg"
if /i "%~1"=="--tcg" set "ACCEL=tcg"
if /i "%~2"=="--tcg" set "ACCEL=tcg"
rem The x86_64 system emulator also boots our 32-bit multiboot kernel.
rem Keep the original i386 emulator for software rendering and checks.
set "EMULATORS=qemu-system-x86_64.exe qemu-system-i386.exe"
if "%ACCEL%"=="tcg" set "EMULATORS=qemu-system-i386.exe qemu-system-x86_64.exe"
for %%Q in (%EMULATORS%) do if not defined EMU set "EMU=%%~$PATH:Q"
if not defined EMU (
  echo Cannot find QEMU. Install qemu-system-i386 or qemu-system-x86_64 and add it to PATH.
  goto :error
)
if not exist "build\i686-release\kernel" goto :build
if not exist "images\luma.img" goto :build
goto :launch

:build
if defined CHECK goto :error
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
rem QEMU falls back during initialization, before the guest starts. Never
rem retry a VM after a guest error or reopen the user's disk a second time.
for %%Q in ("%EMU%") do if /i "%%~nxQ"=="qemu-system-i386.exe" set "ACCEL=tcg"
rem MiniOS needs only a small translation cache. QEMU's default can
rem reserve a full GiB of Windows commit just for generated TCG code.
set "VM=-accel tcg,tb-size=64 -m 768"
if "%ACCEL%"=="whpx:tcg" set "VM=-accel whpx %VM%"
if defined CHECK set "VM=-accel tcg,tb-size=16 -m 128"
set "OPTIONS=%VM% -vga std -rtc base=utc -usb -device usb-tablet -netdev user,id=net0 -device e1000,netdev=net0 -audiodev none,id=audio0 -device ac97,audiodev=audio0 -kernel build/i686-release/kernel -drive file=images/luma.img,format=raw,if=ide,cache=writeback"
if /i "%~1"=="--3d" (
  if not exist "tools\ripplegl.py" goto :standard
  where.exe /q python.exe || goto :standard
  if defined CHECK goto :check3d
  echo Starting MiniOS with the optional Ripple 3D helper. Shut down from the top left menu.
  python.exe -I -B "tools\ripplegl.py" "%EMU%" %OPTIONS% -name "MiniOS - Luma 3D" -display gtk,zoom-to-fit=on -serial none
  if errorlevel 1 goto :error
  exit /b 0
)

:standard
if not defined CHECK echo Starting MiniOS. Shut down from the top left menu to save your work.
if not exist "build\rippleview\release\rippleview.exe" goto :native
if not exist "tools\ripplegl.py" goto :native
where.exe /q python.exe || goto :native
if defined CHECK goto :checkvideo
python.exe -I -B "tools\ripplegl.py" --video-only "%EMU%" %OPTIONS% -name "MiniOS - Luma" -display gtk,zoom-to-fit=on -serial none
if errorlevel 1 goto :error
exit /b 0

:native
if defined CHECK goto :check
"%EMU%" %OPTIONS% -name "MiniOS - Luma" -append "root=auto" -display gtk,zoom-to-fit=on -serial none
if errorlevel 1 goto :error
exit /b 0

:check3d
set "RIPPLEVIEW_SILENT=1"
python.exe -I -B "tools\ripplegl.py" "%EMU%" %OPTIONS% -snapshot -display none -no-reboot -serial stdio -monitor none
exit /b %ERRORLEVEL%

:checkvideo
set "RIPPLEVIEW_SILENT=1"
python.exe -I -B "tools\ripplegl.py" --video-only "%EMU%" %OPTIONS% -snapshot -display none -no-reboot -serial stdio -monitor none
exit /b %ERRORLEVEL%

:check
"%EMU%" %OPTIONS% -append "root=auto console=ttyS0" -snapshot -display none -no-reboot -serial stdio -monitor none
exit /b %ERRORLEVEL%

:error
if not defined CHECK pause
exit /b 1
