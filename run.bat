@echo off

if not exist build\aks.exe (
    echo Building compiler
    call build.bat
    if %errorlevel% neq 0 (
        echo Build failed!
        exit /b 1
    )
)

if "%~1" == "" (
    echo Usage: run.bat ^<file.aks^>
    exit /b 0
)

set "FILE_EXT=%~x1"

if /i "%FILE_EXT%" == ".aks" (
    build\aks.exe run "%~1"
) else if /i "%FILE_EXT%" == ".aksb" (
    build\aks.exe run-bin "%~1"
) else (
    build\aks.exe run "%~1"
)
