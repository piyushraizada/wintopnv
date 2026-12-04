@echo off
setlocal
rem Locate Visual Studio (any edition) with the C++ x64 tools via vswhere.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (echo Visual Studio Installer not found - install VS 2022 Desktop C++ & exit /b 1)
set "VSINSTALL="
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%I"
if not defined VSINSTALL (echo No Visual Studio with Desktop C++ tools found & exit /b 1)
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul
if errorlevel 1 exit /b 1
if not exist build cmake -S . -B build -A x64 -G "Visual Studio 17 2022"
if errorlevel 1 exit /b 1
cmake --build build --config Release -- /nologo /v:m
exit /b %errorlevel%
