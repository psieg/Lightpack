@echo off
setlocal
if defined VSCMD_VER goto :build
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.Component.MSBuild -property installationPath`) do set "VS_INSTALL_DIR=%%i"
if defined VS_INSTALL_DIR call "%VS_INSTALL_DIR%\Common7\Tools\VsDevCmd.bat" -arch=amd64
:build
set "UE_VER_FILE=%~dp0..\..\RELEASE_VERSION"
if not exist "%UE_VER_FILE%" (
    echo ERROR: RELEASE_VERSION not found at "%UE_VER_FILE%" >&2
    exit /b 1
)
set "UE_VER_STR="
for /f "usebackq tokens=1" %%V in ("%UE_VER_FILE%") do (
    if not defined UE_VER_STR set "UE_VER_STR=%%V"
)
if not defined UE_VER_STR (
    echo ERROR: RELEASE_VERSION is empty at "%UE_VER_FILE%" >&2
    exit /b 1
)
set "UE_VER_MAJ="
set "UE_VER_MIN="
set "UE_VER_PAT="
set "UE_VER_BLD="
set "UE_VER_EXTRA="
for /f "tokens=1-5 delims=." %%a in ("%UE_VER_STR%") do (
    set "UE_VER_MAJ=%%a"
    set "UE_VER_MIN=%%b"
    set "UE_VER_PAT=%%c"
    set "UE_VER_BLD=%%d"
    set "UE_VER_EXTRA=%%e"
)
if not defined UE_VER_MAJ (
    echo ERROR: Invalid RELEASE_VERSION "%UE_VER_STR%" >&2
    exit /b 1
)
if defined UE_VER_EXTRA (
    echo ERROR: Invalid RELEASE_VERSION "%UE_VER_STR%" >&2
    exit /b 1
)
set "UE_VER_VALID="
if "%UE_VER_STR%"=="%UE_VER_MAJ%" set "UE_VER_VALID=1"
if "%UE_VER_STR%"=="%UE_VER_MAJ%.%UE_VER_MIN%" set "UE_VER_VALID=1"
if "%UE_VER_STR%"=="%UE_VER_MAJ%.%UE_VER_MIN%.%UE_VER_PAT%" set "UE_VER_VALID=1"
if "%UE_VER_STR%"=="%UE_VER_MAJ%.%UE_VER_MIN%.%UE_VER_PAT%.%UE_VER_BLD%" set "UE_VER_VALID=1"
if not defined UE_VER_VALID (
    echo ERROR: Invalid RELEASE_VERSION "%UE_VER_STR%" >&2
    exit /b 1
)
if not defined UE_VER_MIN set "UE_VER_MIN=0"
if not defined UE_VER_PAT set "UE_VER_PAT=0"
if not defined UE_VER_BLD set "UE_VER_BLD=0"
for %%P in ("%UE_VER_MAJ%" "%UE_VER_MIN%" "%UE_VER_PAT%" "%UE_VER_BLD%") do (
    echo(%%~P| findstr /r "^[0-9][0-9]*$" >nul
    if errorlevel 1 (
        echo ERROR: Invalid numeric version component "%%~P" in "%UE_VER_STR%" >&2
        exit /b 1
    )
)
for %%I in ("%~dp0..\..\..") do set "LIGHTPACK_REPO_ROOT=%%~fI"
if "%LIGHTPACK_REPO_ROOT:~-1%"=="\" set "LIGHTPACK_REPO_ROOT=%LIGHTPACK_REPO_ROOT:~0,-1%"
set "UE_TOOLSET_ARG="
if defined PlatformToolset set "UE_TOOLSET_ARG=/p:PlatformToolset=%PlatformToolset%"
MSBuild.exe UpdateElevate\UpdateElevate.sln /p:Configuration=Release /p:Platform=x64 %UE_TOOLSET_ARG% "/p:UpdateElevatePathMapRoot=%LIGHTPACK_REPO_ROOT%" /p:UpdateElevateProductName=Prismatik /p:UpdateElevateProductVersion=%UE_VER_STR% /p:UpdateElevateProductVersionMajor=%UE_VER_MAJ% /p:UpdateElevateProductVersionMinor=%UE_VER_MIN% /p:UpdateElevateProductVersionPatch=%UE_VER_PAT% /p:UpdateElevateProductVersionBuild=%UE_VER_BLD% /m /nologo /v:m
exit /b %errorlevel%
