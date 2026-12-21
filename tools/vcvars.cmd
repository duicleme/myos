@echo off
rem Called from the project root, inside the caller's setlocal.
if defined MYOS_VC_READY exit /b 0
if /I "%VSCMD_ARG_TGT_ARCH%"=="x64" goto ready
set "VSROOT="
for /f "usebackq delims=" %%V in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%V"
if not defined VSROOT (
    echo No Visual Studio installation with the x64 C++ tools found.
    exit /b 1
)
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
:ready
set "MYOS_VC_READY=1"
set "INCLUDE=%CD%\include;%CD%;%CD%\third_party;%INCLUDE%"
exit /b 0
