@echo off
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto no_toolchain
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSROOT=%%I"
if not defined VSROOT goto no_toolchain
call "%VSROOT%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1

if not exist "%~dp0build" mkdir "%~dp0build" || exit /b 1
pushd "%~dp0build" || exit /b 1
cl /nologo /O2 /W4 /MT /LD ..\src\sr_trace.cpp /Fosr-release.obj /link /out:dinput8.dll || goto failed
cl /nologo /O2 /W4 /MT /DSR_TEST ..\src\sr_trace.cpp /Fosr-selftest.obj /Fesr-selftest.exe || goto failed
sr-selftest.exe || goto failed
dumpbin /nologo /exports dinput8.dll || goto failed
popd
exit /b 0

:failed
popd
exit /b 1

:no_toolchain
echo Visual Studio with the x64 C++ toolchain was not found. 1>&2
exit /b 1
