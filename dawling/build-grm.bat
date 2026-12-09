@echo off
rem ===========================================================================================
rem  Builds GRM Guitar for DAWLing: the plugin app (an APK) DAWLing Phone lists under PLUG.
rem
rem    build-grm.bat              build the app
rem    build-grm.bat install      build it, then install it on the phone plugged in over USB
rem    build-grm.bat clean        throw away the last build first (add install too if you like)
rem
rem  Needs Android Studio (its Java and its Android SDK), and in the SDK: NDK 27.0.12077973 and
rem  CMake 3.22.1. See BUILDING.md next to this file.
rem ===========================================================================================
setlocal
set "HERE=%~dp0"
set "PROJ=%HERE%android"

set "DO_INSTALL="
set "DO_CLEAN="
for %%a in (%*) do (
    if /i "%%a"=="install" set "DO_INSTALL=1"
    if /i "%%a"=="clean" set "DO_CLEAN=1"
)

echo.
echo === GRM Guitar for DAWLing ===
echo.

rem ---- Java: yours if JAVA_HOME is set, else the one inside Android Studio
if defined JAVA_HOME if exist "%JAVA_HOME%\bin\java.exe" goto java_ok
set "JAVA_HOME=%ProgramFiles%\Android\Android Studio\jbr"
if exist "%JAVA_HOME%\bin\java.exe" goto java_ok
set "JAVA_HOME=%LOCALAPPDATA%\Programs\Android Studio\jbr"
if exist "%JAVA_HOME%\bin\java.exe" goto java_ok
echo ERROR: Java wasn't found.
echo   Android Studio has its own: set JAVA_HOME to its "jbr" folder, for example
echo   set JAVA_HOME=C:\Program Files\Android\Android Studio\jbr
goto fail
:java_ok
echo Java:        %JAVA_HOME%

rem ---- the Android SDK: ANDROID_HOME, ANDROID_SDK_ROOT, or where Android Studio puts it
set "SDK=%ANDROID_HOME%"
if not defined SDK set "SDK=%ANDROID_SDK_ROOT%"
if not defined SDK set "SDK=%LOCALAPPDATA%\Android\Sdk"
if exist "%SDK%\platforms" goto sdk_ok
echo ERROR: the Android SDK wasn't found at %SDK%
echo   Set ANDROID_HOME to it: Android Studio shows where it is in Settings, Languages and
echo   Frameworks, Android SDK, "Android SDK Location".
goto fail
:sdk_ok
echo Android SDK: %SDK%
rem (Gradle reads the SDK's place from local.properties)
set "SDKFWD=%SDK:\=/%"
> "%PROJ%\local.properties" echo sdk.dir=%SDKFWD%

if not exist "%SDK%\ndk\27.0.12077973" echo NOTE: NDK 27.0.12077973 isn't installed: Gradle will try to download it. If that fails, install it from Android Studio's SDK Manager, SDK Tools tab, "Show Package Details", NDK.
if not exist "%SDK%\cmake\3.22.1" echo NOTE: CMake 3.22.1 isn't installed: Gradle will try to download it. If that fails, install it from Android Studio's SDK Manager, SDK Tools tab, "Show Package Details", CMake.

rem ---- cppgrm (the GRM engine's one header): CMake fetches it with git, or a copy you have
set "CPPGRM=%CPPGRM_DIR%"
if defined CPPGRM goto cppgrm_ok
where git >nul 2>nul
if not errorlevel 1 goto cppgrm_ok
if exist "%HERE%..\build\_deps\cppgrm-src\grm.hpp" set "CPPGRM=%HERE%..\build\_deps\cppgrm-src"
if exist "%HERE%..\..\cppgrm\grm.hpp" set "CPPGRM=%HERE%..\..\cppgrm"
if defined CPPGRM goto cppgrm_ok
echo ERROR: git isn't installed, and no copy of cppgrm was found.
echo   Install git (https://git-scm.com), or clone https://github.com/innermost47/cppgrm next to
echo   grm-guitar-vst, or set CPPGRM_DIR to a folder that has grm.hpp.
goto fail
:cppgrm_ok
set "GRADLE_ARGS="
if defined CPPGRM set "GRADLE_ARGS=-Pgrm.cppgrm=%CPPGRM%"
if defined CPPGRM echo cppgrm:      %CPPGRM%
if not defined CPPGRM echo cppgrm:      fetched from GitHub by CMake
echo.

rem ---- build
pushd "%PROJ%"
if defined DO_CLEAN call gradlew.bat clean
call gradlew.bat assembleRelease %GRADLE_ARGS%
if errorlevel 1 goto build_failed
popd

set "APK=%PROJ%\app\build\outputs\apk\release\app-release.apk"
if not exist "%APK%" goto no_apk
echo.
echo Built: %APK%

rem ---- install on the phone
if not defined DO_INSTALL goto done
set "ADB=%SDK%\platform-tools\adb.exe"
if exist "%ADB%" goto adb_ok
echo ERROR: adb wasn't found (%ADB%). Install "Android SDK Platform-Tools" from the SDK Manager.
goto fail
:adb_ok
echo.
echo Installing on the phone...
"%ADB%" install -r "%APK%"
if errorlevel 1 goto install_failed
echo.
echo Installed. In DAWLing: an instrument's type PLUG, then GRM Guitar.
goto done

:build_failed
popd
echo.
echo ERROR: the build failed (the messages above say why). See BUILDING.md, "If it goes wrong".
goto fail
:no_apk
echo ERROR: the build said it worked but the APK isn't at %APK%
goto fail
:install_failed
echo.
echo ERROR: installing failed. Is the phone plugged in, unlocked, with USB debugging on and this
echo computer allowed? ("%ADB%" devices lists the phones it sees.)
goto fail

:done
echo.
if "%~1"=="" pause
endlocal
exit /b 0

:fail
echo.
if "%~1"=="" pause
endlocal
exit /b 1
