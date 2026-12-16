@echo off
setlocal EnableExtensions EnableDelayedExpansion

rem ============================================================================
rem RomMulus — Windows x86_64 launcher (bin\rommulus.cmd)
rem
rem Resolves installation paths relative to this script, seeds bundled libretro
rem cores into %LOCALAPPDATA%\RomMulus\data\cores, prepends bin\ to PATH so
rem rommulus_player.exe is discoverable, and launches the Compose Desktop app
rem using the bundled jlink JVM runtime (lib\runtime\bin\javaw.exe or java.exe).
rem
rem Environment:
rem   ROMMULUS_NO_CORE_SEED=1  skip copying/updating bundled cores in LocalAppData
rem   ROMMULUS_CONSOLE=1       run with java.exe attached to the console (for logs)
rem ============================================================================

set "BIN_DIR=%~dp0"
if "%BIN_DIR:~-1%"=="\" set "BIN_DIR=%BIN_DIR:~0,-1%"
for %%I in ("%BIN_DIR%\..") do set "APP_ROOT=%%~fI"

if not exist "%APP_ROOT%\lib\rommulus\app.jar" (
    echo rommulus: error: missing %APP_ROOT%\lib\rommulus\app.jar 1>&2
    exit /b 3
)
if not exist "%APP_ROOT%\bin\rommulus_player.exe" (
    echo rommulus: error: missing %APP_ROOT%\bin\rommulus_player.exe 1>&2
    exit /b 3
)

rem Select JVM: bundled jlink runtime first, then JAVA_HOME, then PATH.
set "JAVA_EXE="
set "JAVA_BINARY_NAME=javaw.exe"
if "%ROMMULUS_CONSOLE%"=="1" set "JAVA_BINARY_NAME=java.exe"

if exist "%APP_ROOT%\lib\runtime\bin\%JAVA_BINARY_NAME%" (
    set "JAVA_EXE=%APP_ROOT%\lib\runtime\bin\%JAVA_BINARY_NAME%"
    set "JAVA_HOME=%APP_ROOT%\lib\runtime"
) else if exist "%APP_ROOT%\lib\runtime\bin\java.exe" (
    set "JAVA_EXE=%APP_ROOT%\lib\runtime\bin\java.exe"
    set "JAVA_HOME=%APP_ROOT%\lib\runtime"
) else if defined JAVA_HOME if exist "%JAVA_HOME%\bin\%JAVA_BINARY_NAME%" (
    set "JAVA_EXE=%JAVA_HOME%\bin\%JAVA_BINARY_NAME%"
) else (
    for %%P in (%JAVA_BINARY_NAME%) do set "JAVA_EXE=%%~$PATH:P"
)

if not defined JAVA_EXE (
    echo rommulus: error: no usable Java 17+ runtime found 1>&2
    exit /b 5
)

rem Seed bundled libretro core DLLs into %LOCALAPPDATA%\RomMulus\data\cores.
if not "%ROMMULUS_NO_CORE_SEED%"=="1" (
    set "DATA_BASE=%LOCALAPPDATA%"
    if not defined DATA_BASE set "DATA_BASE=%USERPROFILE%\AppData\Local"
    set "CORES_DEST=!DATA_BASE!\RomMulus\data\cores"
    if not exist "!CORES_DEST!" mkdir "!CORES_DEST!" >nul 2>&1
    for %%F in ("%APP_ROOT%\lib\rommulus\cores\*.dll") do (
        set "DEST_FILE=!CORES_DEST!\%%~nxF"
        if not exist "!DEST_FILE!" (
            copy /Y "%%~fF" "!DEST_FILE!" >nul
        ) else (
            fc /B "%%~fF" "!DEST_FILE!" >nul 2>&1
            if errorlevel 1 copy /Y "%%~fF" "!DEST_FILE!" >nul
        )
    )
)

set "PATH=%APP_ROOT%\bin;%PATH%"
set "APP_CLASSPATH=%APP_ROOT%\lib\rommulus\app.jar;%APP_ROOT%\lib\rommulus\lib\*"

if "%ROMMULUS_CONSOLE%"=="1" (
    "%JAVA_EXE%" -cp "%APP_CLASSPATH%" com.romm.desktop.MainKt %*
    exit /b %ERRORLEVEL%
) else (
    start "" "%JAVA_EXE%" -cp "%APP_CLASSPATH%" com.romm.desktop.MainKt %*
    exit /b 0
)
