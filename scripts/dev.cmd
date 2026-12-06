@echo off
setlocal EnableExtensions

rem Windows build helper. It locates Visual Studio through vswhere.
set "VS_INSTALLER=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer"
if exist "%VS_INSTALLER%" set "PATH=%VS_INSTALLER%;%PATH%"
rem Override CX_VCVARS to use a specific vcvars64.bat.
if defined CX_VCVARS goto have_vcvars

set "VSPATH="
set "VSWHERE=%VS_INSTALLER%\vswhere.exe"
if not exist "%VSWHERE%" goto no_vcvars
for /f "usebackq tokens=*" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%I"
if defined VSPATH set "CX_VCVARS=%VSPATH%\VC\Auxiliary\Build\vcvars64.bat"

:no_vcvars
if not defined CX_VCVARS (
    echo [cx] Visual Studio with the C++ toolchain was not found.
    echo [cx] Install the Desktop development with C++ workload,
    echo [cx] or set CX_VCVARS to the full path of vcvars64.bat.
    exit /b 1
)

:have_vcvars
if not exist "%CX_VCVARS%" (
    echo [cx] vcvars64.bat not found: %CX_VCVARS%
    exit /b 1
)

call "%CX_VCVARS%" >nul
if errorlevel 1 (
    echo [cx] failed to initialize the MSVC environment
    exit /b 1
)

for %%I in ("%CX_VCVARS%\..\..\..\..") do set "VSROOT=%%~fI"
set "CMAKE=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe"
set "NINJA=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja\ninja.exe"

if not exist "%CMAKE%" (
    echo [cx] Visual Studio CMake not found: %CMAKE%
    exit /b 1
)
if not exist "%NINJA%" (
    echo [cx] Visual Studio Ninja not found: %NINJA%
    exit /b 1
)

set "PATH=%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin;%VSROOT%\Common7\IDE\CommonExtensions\Microsoft\CMake\Ninja;%PATH%"

if /I "%~1"=="configure" goto configure
if /I "%~1"=="build" goto build
if /I "%~1"=="test" goto test
if /I "%~1"=="release" goto release
if /I "%~1"=="all" goto all
if "%~1"=="" goto all
echo usage: scripts\dev.cmd [configure^|build^|test^|release^|all]
exit /b 2

:configure
"%CMAKE%" --preset msvc-debug
exit /b %errorlevel%

:build
"%CMAKE%" --build --preset msvc-debug
exit /b %errorlevel%

:test
"%CMAKE%" --build --preset msvc-debug
if errorlevel 1 exit /b %errorlevel%
ctest --preset msvc-debug
exit /b %errorlevel%

:release
"%CMAKE%" --preset msvc-release
if errorlevel 1 exit /b %errorlevel%
"%CMAKE%" --build --preset msvc-release
exit /b %errorlevel%

:all
"%CMAKE%" --preset msvc-debug
if errorlevel 1 exit /b %errorlevel%
"%CMAKE%" --build --preset msvc-debug
if errorlevel 1 exit /b %errorlevel%
ctest --preset msvc-debug
exit /b %errorlevel%
