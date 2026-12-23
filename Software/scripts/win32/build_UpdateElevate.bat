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
set "UE_VER_EXTRA_TOK="
set "UE_VER_EXTRA_LINE="
for /f "usebackq tokens=1,2" %%V in ("%UE_VER_FILE%") do (
    if defined UE_VER_STR (
        set "UE_VER_EXTRA_LINE=1"
    ) else (
        set "UE_VER_STR=%%V"
        set "UE_VER_EXTRA_TOK=%%W"
    )
)
if not defined UE_VER_STR (
    echo ERROR: RELEASE_VERSION is empty at "%UE_VER_FILE%" >&2
    exit /b 1
)
if defined UE_VER_EXTRA_LINE (
    echo ERROR: RELEASE_VERSION must contain only a single version line >&2
    exit /b 1
)
if defined UE_VER_EXTRA_TOK (
    echo ERROR: RELEASE_VERSION must not contain trailing tokens >&2
    exit /b 1
)
call :parse_version || exit /b 1
for %%I in ("%~dp0..\..\..") do set "LIGHTPACK_REPO_ROOT=%%~fI"
if "%LIGHTPACK_REPO_ROOT:~-1%"=="\" set "LIGHTPACK_REPO_ROOT=%LIGHTPACK_REPO_ROOT:~0,-1%"
set "UE_TOOLSET_ARG="
if defined PlatformToolset set "UE_TOOLSET_ARG=/p:PlatformToolset=%PlatformToolset%"
MSBuild.exe UpdateElevate\UpdateElevate.sln /t:Rebuild /p:Configuration=Release /p:Platform=x64 %UE_TOOLSET_ARG% "/p:UpdateElevatePathMapRoot=%LIGHTPACK_REPO_ROOT%" /p:UpdateElevateProductName=Prismatik /p:UpdateElevateProductVersion=%UE_VER_STR% /p:UpdateElevateProductVersionMajor=%UE_VER_MAJ% /p:UpdateElevateProductVersionMinor=%UE_VER_MIN% /p:UpdateElevateProductVersionPatch=%UE_VER_PAT% /p:UpdateElevateProductVersionBuild=%UE_VER_BLD% /m /nologo /v:m
exit /b %errorlevel%

:parse_version
setlocal EnableDelayedExpansion
if not defined UE_VER_STR (
    echo ERROR: RELEASE_VERSION is empty >&2
    endlocal & exit /b 1
)
set "MAJ="
set "MIN="
set "PAT="
set "BLD="
set "EXTRA="
for /f "tokens=1-5 delims=." %%a in ("!UE_VER_STR!") do (
    set "MAJ=%%a"
    set "MIN=%%b"
    set "PAT=%%c"
    set "BLD=%%d"
    set "EXTRA=%%e"
)
if not defined MAJ (
    echo ERROR: Invalid RELEASE_VERSION "!UE_VER_STR!" >&2
    endlocal & exit /b 1
)
if defined EXTRA (
    echo ERROR: Invalid RELEASE_VERSION "!UE_VER_STR!" >&2
    endlocal & exit /b 1
)
call :validate_u16 MAJ || (endlocal & exit /b 1)
if defined MIN (
    call :validate_u16 MIN || (endlocal & exit /b 1)
)
if defined PAT (
    call :validate_u16 PAT || (endlocal & exit /b 1)
)
if defined BLD (
    call :validate_u16 BLD || (endlocal & exit /b 1)
)
set "RECON=!MAJ!"
if defined MIN set "RECON=!RECON!.!MIN!"
if defined PAT set "RECON=!RECON!.!PAT!"
if defined BLD set "RECON=!RECON!.!BLD!"
if not "!UE_VER_STR!"=="!RECON!" (
    echo ERROR: Invalid RELEASE_VERSION "!UE_VER_STR!" >&2
    endlocal & exit /b 1
)
if not defined MIN set "MIN=0"
if not defined PAT set "PAT=0"
if not defined BLD set "BLD=0"
endlocal & set "UE_VER_MAJ=%MAJ%" & set "UE_VER_MIN=%MIN%" & set "UE_VER_PAT=%PAT%" & set "UE_VER_BLD=%BLD%"
exit /b 0

:validate_u16
setlocal EnableDelayedExpansion
set "VAL=!%~1!"
if not defined VAL (
    echo ERROR: Empty version component %~1 in "!UE_VER_STR!" >&2
    endlocal & exit /b 1
)
set SAFE=!VAL:"=x!
set "SAFE=!SAFE:;=x!"
set "BAD="
for /f "delims=0123456789" %%C in ("!SAFE!") do set "BAD=1"
if defined BAD (
    echo ERROR: Invalid numeric version component %~1 in "!UE_VER_STR!" >&2
    endlocal & exit /b 1
)
if "!SAFE:~0,1!"=="0" if not "!SAFE!"=="0" (
    echo ERROR: Leading zero in version component %~1 in "!UE_VER_STR!" >&2
    endlocal & exit /b 1
)
if not "!SAFE:~5!"=="" (
    echo ERROR: Version component %~1 exceeds 65535 in "!UE_VER_STR!" >&2
    endlocal & exit /b 1
)
if !SAFE! gtr 65535 (
    echo ERROR: Version component %~1 exceeds 65535 in "!UE_VER_STR!" >&2
    endlocal & exit /b 1
)
endlocal
exit /b 0
