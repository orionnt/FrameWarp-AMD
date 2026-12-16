@echo off
rem Tests that run without the game: the mouse, the timing, and the warp on a drawn scene (that one needs a D3D12 card).
rem Needs Visual Studio 2022 or newer (or its Build Tools) with "Desktop development with C++",
rem plus Git.
setlocal

call "%~dp0..\scripts\fetch-deps.bat" || exit /b 1

set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo Visual Studio was not found. Install Visual Studio or its Build Tools with the C++ workload.
    exit /b 1
)
set "VSDIR="
for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR (
    echo No Visual Studio installation with the C++ tools was found.
    exit /b 1
)
rem Newer Visual Studio versions call vswhere from inside vcvars and expect it on PATH.
set "PATH=%PATH%;%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

cd /d "%~dp0.."
if not exist build mkdir build
if not exist build\t mkdir build\t
set "F=/nologo /std:c++20 /O2 /EHsc /MD /W3 /permissive- /D_CRT_SECURE_NO_WARNINGS /DNOMINMAX /UNDEBUG"
set "L=/link /NOLOGO d3d12.lib dxgi.lib dxguid.lib d3dcompiler.lib user32.lib"
for %%t in (drive_arc pan_clock slow_pan render_input mouse_latency) do (
    cl %F% tests\%%t.cpp /Fo:build\t\ /Fe:build\%%t.exe %L% || exit /b 1
    build\%%t.exe || (echo FAILED %%t & exit /b 1)
)
cl %F% tests\openwarp_test.cpp src\openwarp.cpp /Fo:build\t\ /Fe:build\openwarp_test.exe %L% || exit /b 1
build\openwarp_test.exe || (echo FAILED openwarp_test & exit /b 1)
for %%t in (overlay_test recorder_test) do (
    cl %F% tests\%%t.cpp /Fo:build\t\ /Fe:build\%%t.exe %L% || exit /b 1
    build\%%t.exe || (echo FAILED %%t & exit /b 1)
)
rem Replays frames recorded in the game (framewarp-capture.on). Only built here: it needs a recording.
cl %F% tests\replay_test.cpp src\realwarp.cpp src\openwarp.cpp /Fo:build\t\ /Fe:build\replay_test.exe %L% || exit /b 1
echo ALL PASSED
