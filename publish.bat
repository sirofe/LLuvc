@echo off
setlocal enabledelayedexpansion
rem ============================================================
rem  LLuvc - one-click publish to GitHub
rem
rem  Usage:
rem    publish.bat ^<your-github-username^>
rem
rem  Token (choose one):
rem    set LLUVC_GH_TOKEN=ghp_xxxxxxxx
rem    or put it in %USERPROFILE%\.lluvc_token
rem
rem  Steps:
rem    1) check gh / git
rem    2) create public repo ^<user^>/LLuvc (reuse if exists)
rem    3) push main branch
rem    4) create release v1.0.0 and upload both APKs
rem ============================================================

cd /d "%~dp0"

rem ---- locate git / gh (auto-detect, override with GIT_BIN / GH_BIN) ----
set GIT=%GIT_BIN%
set GH=%GH_BIN%
if "%GIT%"=="" (
    if exist "J:\_tools\git\cmd\git.exe" set GIT=J:\_tools\git\cmd\git.exe
)
if "%GIT%"=="" (
    for /f "delims=" %%i in ('where git 2^>nul') do if "%GIT%"=="" set GIT=%%i
)
if "%GH%"=="" (
    if exist "J:\_tools\gh\bin\gh.exe" set GH=J:\_tools\gh\bin\gh.exe
)
if "%GH%"=="" (
    for /f "delims=" %%i in ('where gh 2^>nul') do if "%GH%"=="" set GH=%%i
)

set USERNAME=%1
if "%USERNAME%"=="" (
    echo Usage: publish.bat ^<your-github-username^>
    exit /b 1
)

rem ---- token ----
if "%LLUVC_GH_TOKEN%"=="" (
    if exist "%USERPROFILE%\.lluvc_token" (
        set /p LLUVC_GH_TOKEN=<"%USERPROFILE%\.lluvc_token"
    )
)
if "%LLUVC_GH_TOKEN%"=="" (
    echo.
    echo [ERROR] No token found.
    echo.
    echo   Option 1:  set LLUVC_GH_TOKEN=ghp_xxxxxxxx
    echo   Option 2:  create %USERPROFILE%\.lluvc_token containing the token
    echo.
    echo Generate one at https://github.com/settings/tokens  (scope: repo)
    exit /b 1
)

echo === 1/4 check tools ===
if not exist "%GIT%" ( echo [ERROR] git not found: %GIT% & exit /b 1 )
if not exist "%GH%"  ( echo [ERROR] gh not found: %GH%  & exit /b 1 )
"%GIT%" --version
"%GH%" --version

echo.
echo === 2/4 login ===
echo %LLUVC_GH_TOKEN%| "%GH%" auth login --with-token
if errorlevel 1 ( echo [ERROR] gh login failed, check token & exit /b 1 )

echo.
echo === 3/4 create repo and push ===
"%GH%" repo view %USERNAME%/LLuvc >nul 2>&1
if errorlevel 1 (
    echo Creating repo %USERNAME%/LLuvc ...
    "%GH%" repo create %USERNAME%/LLuvc --public --description "LLuvc - three-channel UVC camera HTTP MJPEG streamer (Android / Quest / PICO)"
) else (
    echo Repo exists, pushing
)

"%GIT%" remote remove origin >nul 2>&1
"%GIT%" remote add origin https://github.com/%USERNAME%/LLuvc.git
"%GIT%" push -u origin main
if errorlevel 1 ( echo [ERROR] push failed & exit /b 1 )

echo.
echo === 4/4 create release and upload APKs ===
"%GH%" release view v1.0.0 --repo %USERNAME%/LLuvc >nul 2>&1
if errorlevel 1 (
    "%GH%" release create v1.0.0 --repo %USERNAME%/LLuvc --title "LLuvc v1.0.0" --notes "First release. Install: adb install -r LLuvc-release.apk"
) else (
    echo Release v1.0.0 exists, uploading assets
)

if exist "dist\LLuvc-release.apk" (
    "%GH%" release upload v1.0.0 "dist\LLuvc-release.apk" --repo %USERNAME%/LLuvc --clobber
)
if exist "dist\LLuvc-debug.apk" (
    "%GH%" release upload v1.0.0 "dist\LLuvc-debug.apk" --repo %USERNAME%/LLuvc --clobber
)

echo.
echo ============================================================
echo  Done.
echo  Repo:    https://github.com/%USERNAME%/LLuvc
echo  Release: https://github.com/%USERNAME%/LLuvc/releases/tag/v1.0.0
echo ============================================================
endlocal
