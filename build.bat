@echo off
setlocal
rem ============================================================
rem  LLuvc - Android build script
rem
rem  IMPORTANT: this project MUST be built from an ASCII-only path.
rem  AGP refuses non-ASCII project paths on Windows. If the repo lives
rem  under a CJK folder, copy it to e.g. J:\android\LLuvc first.
rem
rem  Usage:
rem    build.bat debug    : assembleDebug
rem    build.bat release  : assembleRelease
rem    build.bat test     : unit tests
rem ============================================================

cd /d "%~dp0"

rem ---- toolchain locations (override with env vars if needed) ----
if "%JAVA_HOME%"=="" set JAVA_HOME=J:\_android_toolchain\jdk21\jdk-21.0.13.1+2
if "%ANDROID_HOME%"=="" set ANDROID_HOME=J:\_android_toolchain\sdk
if "%ANDROID_SDK_ROOT%"=="" set ANDROID_SDK_ROOT=%ANDROID_HOME%
set GRADLE_BIN=%GRADLE_BIN%

if "%GRADLE_BIN%"=="" (
    if exist gradlew.bat (
        set GRADLE_BIN=gradlew.bat
    ) else (
        echo ERROR: gradlew.bat not found and GRADLE_BIN not set.
        exit /b 1
    )
)

set MODE=%1
if "%MODE%"=="" set MODE=debug

if /i "%MODE%"=="test"    goto :test
if /i "%MODE%"=="release" goto :release
goto :debug

:test
echo === unit tests ===
call %GRADLE_BIN% testDebugUnitTest --no-daemon
exit /b %errorlevel%

:release
echo === assembleRelease ===
call %GRADLE_BIN% assembleRelease --no-daemon
if errorlevel 1 exit /b 1
echo.
echo Done: app\build\outputs\apk\release\app-release.apk
exit /b 0

:debug
echo === assembleDebug ===
call %GRADLE_BIN% assembleDebug --no-daemon
if errorlevel 1 exit /b 1
echo.
echo Done: app\build\outputs\apk\debug\app-debug.apk
exit /b 0
