@echo off
setlocal
set "GAME_TITLE=Need for Speed Carbon"
set "GAME_XBE=default.xbe"
set "GAME_TOML=config/carbon.toml"
set "GEN_DIR=generated/carbon"
title %GAME_TITLE% - Build
cd /d "%~dp0"
echo.
echo   %GAME_TITLE%
echo   ================================
echo.

set "PF86=%ProgramFiles(x86)%"
set "VSWHERE=%PF86%\Microsoft Visual Studio\Installer\vswhere.exe"
set "TOOLS=%CD%\out\build\android-tools-carbon"
if not defined ANDROID_HOME set "ANDROID_HOME=D:\DevTools\Android_Studio_Sdk"
set "NDK=%ANDROID_HOME%\ndk\28.2.13676358"
rem CMake 3.31.6 is what the release workflow installs; 3.22.1 stays as a fallback for a PC that only has that
set "SDKCMAKE=%ANDROID_HOME%\cmake\3.31.6\bin"
if not exist "%SDKCMAKE%\cmake.exe" set "SDKCMAKE=%ANDROID_HOME%\cmake\3.22.1\bin"

rem ---------------------------------------------------------------- tools
echo [1/5] Tools
if not exist "%ANDROID_HOME%\platforms" goto :nosdk
if not exist "%NDK%\toolchains\llvm\prebuilt\windows-x86_64\bin\clang-cl.exe" goto :nosdk
if not exist "%SDKCMAKE%\cmake.exe" goto :nosdk
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if not defined VSDIR set "VSDIR=D:\VisualStudioAPP\VisualStudio"
if not exist "%VSDIR%\Common7\Tools\VsDevCmd.bat" (
    echo       Visual Studio with "Desktop development with C++" was not found: the recompiler links with its tools.
    goto :fail
)
rem -vcvars_ver is this PC's toolset; the release workflow's Visual Studio takes the default one
if defined CI ( call "%VSDIR%\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64 >nul ) else ( call "%VSDIR%\Common7\Tools\VsDevCmd.bat" -arch=amd64 -host_arch=amd64 -vcvars_ver=14.44 >nul )
set "PATH=%SDKCMAKE%;%PATH%"
rem Visual Studio's own Clang when it has it, else the NDK's: both build the recompiler for Windows
set "CLANGCL=%VSDIR%/VC/Tools/Llvm/x64/bin/clang-cl.exe"
if not exist "%CLANGCL%" set "CLANGCL=%NDK%/toolchains/llvm/prebuilt/windows-x86_64/bin/clang-cl.exe"
where git >nul 2>nul || (echo       git is missing: https://git-scm.com/download/win & goto :fail)
rem the release workflow's setup-java provides JAVA_HOME already; only fall back to the local JDK otherwise
if not defined JAVA_HOME set "JAVA_HOME=C:\Program Files\Eclipse Adoptium\jdk-21.0.11.10-hotspot"

rem ---------------------------------------------------------------- the xbe
echo [2/5] %GAME_XBE%
if exist assets\%GAME_XBE% goto :havexbe
set "ISO="
for %%f in (assets\*.iso iso\*.iso) do if not defined ISO set "ISO=%%f"
if not defined ISO goto :nogame
where python >nul 2>nul || (echo       %GAME_XBE% is not in assets and Python is missing to take it from %ISO%. & goto :nogame)
if not exist assets mkdir assets
echo       taking it from %ISO%
python -I tools\xdvdfs.py "%ISO%" %GAME_XBE% assets\%GAME_XBE% || goto :fail
:havexbe

rem ---------------------------------------------------------------- recompiler
echo [3/5] Recompiler
set "CLANGCL_CMAKE=%CLANGCL:\=/%"
set "MSVC_LINK=%VCToolsInstallDir%bin\Hostx64\x64\link.exe"
set "MSVC_LINK=%MSVC_LINK:\=/%"
cmake -S tools -B "%TOOLS%" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCMAKE_C_COMPILER=%CLANGCL_CMAKE%" "-DCMAKE_CXX_COMPILER=%CLANGCL_CMAKE%" "-DCMAKE_LINKER=%MSVC_LINK%" >nul || goto :fail
cmake --build "%TOOLS%" >nul || goto :fail
set /p SDK=<"%TOOLS%\sdk_dir.txt"
set "SDK=%SDK:/=\%"
findstr /b /l /c:"[symbols]" config\carbon.toml >nul 2>nul && goto :recompile
"%TOOLS%\xbe_symbols.exe" assets\%GAME_XBE% "%SDK%\xdk" --out %GAME_TOML% || goto :fail
echo       run build_carbon.bat again to recompile with the new symbols

:recompile
echo [4/5] Recompiling %GAME_XBE% into %GEN_DIR%
"%TOOLS%\xbe_recomp.exe" %GAME_TOML% --xdk "%SDK%\xdk" >nul || goto :fail

rem ---------------------------------------------------------------- Android
echo [5/5] APK: the game code for arm64, 30 to 90 minutes the first time
if not exist local.properties echo sdk.dir=%ANDROID_HOME:\=/%> local.properties
rem version: UTC date-hour, the same scheme the release workflow and the server build script use, so
rem GoFile, PC and CI builds share one version space; the workflow passes its own through GRADLE_ARGS
echo %GRADLE_ARGS% | findstr /C:"-PversionCode" >nul
if %ERRORLEVEL%==0 goto :haveversion
for /f %%i in ('powershell -NoProfile -Command "(Get-Date).ToUniversalTime().ToString('yyyyMMddHH')"') do set "VCODE=%%i"
for /f %%i in ('powershell -NoProfile -Command "(Get-Date).ToUniversalTime().ToString('yyyy.MM.dd.HH')"') do set "VNAME=%%i"
set "GRADLE_ARGS=%GRADLE_ARGS% -PversionCode=%VCODE% -PversionName=%VNAME%"
:haveversion
echo %GRADLE_ARGS% | findstr /C:"-Ppgo=" >nul
if errorlevel 1 if exist pgo\carbon.profdata set "GRADLE_ARGS=%GRADLE_ARGS% -Ppgo=use -PpgoProfile=pgo/carbon.profdata"
call gradlew.bat assembleRelease -Pgame=carbon -PxbeGenerated="%GEN_DIR%" -PxbeImage=assets/%GAME_XBE% -PxbeConfig=%GAME_TOML% -PxbeGameDir=carbon -PappId=com.racas.carbon %GRADLE_ARGS% || goto :fail

echo.
echo   %GAME_TITLE% for Android built.
echo   app\build\outputs\apk\release\app-release.apk
echo.
echo   Install it with: adb install -r app\build\outputs\apk\release\app-release.apk
echo   Then copy the game files to the phone, see README.md.
echo.
if not defined CI pause
exit /b 0

:nosdk
echo       The Android SDK was not found complete. Install Android Studio, then in its SDK Manager:
echo       Android SDK Platform 34, NDK 28.2.13676358 and CMake 3.31.6.
goto :fail

:nogame
echo   Put the game in the assets folder first: %GAME_XBE% from the USA release, or its disc image (.iso)
echo     %CD%\assets
goto :fail

:fail
echo.
echo   BUILD FAILED. Read the last message above.
echo.
if not defined CI pause
exit /b 1