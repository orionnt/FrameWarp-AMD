@echo off
rem Builds the add-on: build\FrameWarp.addon64
rem Needs Visual Studio 2022 or newer (or its Build Tools) with "Desktop development with C++",
rem plus Git.
setlocal

call "%~dp0scripts\fetch-deps.bat" || exit /b 1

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

cd /d "%~dp0"
if not exist build mkdir build
cl /nologo /std:c++20 /O2 /EHsc /MD /LD /W3 /permissive- /D_CRT_SECURE_NO_WARNINGS /I deps\reshade\include /I deps\imgui src\framewarp.cpp src\openwarp.cpp src\realwarp.cpp /Fo:build\ /Fe:build\FrameWarp.addon64 /link /NOLOGO /IMPLIB:build\framewarp.lib d3d12.lib d3dcompiler.lib dxgi.lib dxguid.lib user32.lib advapi32.lib version.lib || exit /b 1
echo.
echo Built %~dp0build\FrameWarp.addon64
echo Copy it into the game's bin\x64 folder. See README.md for what else it needs.
