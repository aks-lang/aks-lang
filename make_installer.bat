@echo off
setlocal
echo Building AKS Native GUI Installer (aks-installer.exe)...

where cl.exe >nul 2>nul
if %errorlevel% neq 0 (
    if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat" (
        call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
    ) else if exist "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvarsall.bat" (
        call "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvarsall.bat" x64
    ) else if exist "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvarsall.bat" (
        call "C:\Program Files\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\Build\vcvarsall.bat" x64
    ) else if exist "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" (
        call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
    ) else (
        echo Error: cl.exe not found in PATH and Visual Studio was not found.
        exit /b 1
    )
)

set CFLAGS=/O2 /W3 /EHsc /D_CRT_SECURE_NO_WARNINGS /DNDEBUG /nologo /utf-8
set GUI_LIBS=user32.lib gdi32.lib comctl32.lib shell32.lib advapi32.lib ole32.lib gdiplus.lib

if not exist build\obj mkdir build\obj

set RES_FILE=
if exist src\installer\installer.rc (
    rc.exe /nologo /fo build\obj\installer.res src\installer\installer.rc >nul 2>nul
    if exist build\obj\installer.res set RES_FILE=build\obj\installer.res
)

echo [1/4] Compiling native GUI installer engine (src\installer\gui_installer.cpp)...
cl.exe %CFLAGS% /Isrc\installer /Iinclude /Fdbuild\vc140.pdb /Fobuild\obj\ /Fe:build\gui_installer_stub.exe src\installer\gui_installer.cpp %RES_FILE% %GUI_LIBS% /link /SUBSYSTEM:WINDOWS
if %errorlevel% neq 0 (
    echo [ERROR] Failed to compile GUI installer stub.
    exit /b 1
)

echo [2/4] Compiling package bundler (src\installer\pack_installer.c)...
cl.exe %CFLAGS% /Iinclude /Fdbuild\vc140.pdb /Fobuild\obj\ /Fe:build\pack_installer.exe src\installer\pack_installer.c
if %errorlevel% neq 0 (
    echo [ERROR] Failed to compile packager.
    exit /b 1
)

set AKS_VER=1.1.0
if exist VERSION set /p AKS_VER=<VERSION
set INSTALLER_OUT=build\aks-installer-v%AKS_VER%.exe
if not "%~1"=="" set INSTALLER_OUT=%~1

echo [3/4] Packaging distribution components into %INSTALLER_OUT%...
build\pack_installer.exe build\gui_installer_stub.exe %INSTALLER_OUT%
if %errorlevel% neq 0 (
    echo [ERROR] Packaging failed.
    exit /b 1
)
copy /y %INSTALLER_OUT% build\aks-installer.exe >nul 2>nul

echo [4/4] Cleaning build artifacts...
del /f /q build\gui_installer_stub.exe build\gui_installer_stub.exe.manifest build\pack_installer.exe build\obj\gui_installer.obj build\obj\pack_installer.obj build\obj\installer.res 2>nul

echo.
echo GUI Installer Build Complete: %INSTALLER_OUT%
echo Also available as: build\aks-installer.exe
echo Double-click '%INSTALLER_OUT%' to launch the Installer, or run '%INSTALLER_OUT% --silent' for headless installation.

