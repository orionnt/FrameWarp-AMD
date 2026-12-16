@echo off
rem Builds the setup program: build\setup\FrameWarp-AMD-Setup.exe
rem Needs the .NET 10 SDK, and build\FrameWarp.addon64 from build.bat. That exact file goes inside.
setlocal
cd /d "%~dp0"
if not exist build\FrameWarp.addon64 (echo Run build.bat first. & exit /b 1)
where dotnet >nul 2>nul || (echo The .NET 10 SDK was not found. & exit /b 1)
dotnet publish installer -c Release -o build\setup -warnaserror || exit /b 1
echo.
echo Built %~dp0build\setup\FrameWarp-AMD-Setup.exe
