@echo off
setlocal
if defined VSCMD_VER goto :build
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.Component.MSBuild -property installationPath`) do set "VS_INSTALL_DIR=%%i"
if defined VS_INSTALL_DIR call "%VS_INSTALL_DIR%\Common7\Tools\VsDevCmd.bat" -arch=amd64
:build
for %%I in ("%~dp0..\..\..") do set "LIGHTPACK_REPO_ROOT=%%~fI"
if "%LIGHTPACK_REPO_ROOT:~-1%"=="\" set "LIGHTPACK_REPO_ROOT=%LIGHTPACK_REPO_ROOT:~0,-1%"
set "UE_TOOLSET_ARG="
if defined PlatformToolset set "UE_TOOLSET_ARG=/p:PlatformToolset=%PlatformToolset%"
MSBuild.exe UpdateElevate\UpdateElevate.sln /p:Configuration=Release /p:Platform=x64 %UE_TOOLSET_ARG% /p:ForceImportBeforeCppTargets="%~dp0UpdateElevate.Deterministic.props" /p:LightpackRepoRoot="%LIGHTPACK_REPO_ROOT%" /m /nologo /v:m
exit /b %errorlevel%
