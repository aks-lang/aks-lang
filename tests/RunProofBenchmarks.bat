@echo off
setlocal enabledelayedexpansion

where cl.exe >nul 2>nul
if %errorlevel% neq 0 (
    if exist "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" (
        call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul
    ) else if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat" (
        call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul
    )
)

echo Building native compiled baselines...
if not exist build\obj mkdir build\obj
if not exist build\tests mkdir build\tests
cl.exe /O2 /Oi /Ot /arch:AVX2 /fp:fast /DNDEBUG /W3 /Fdbuild\vc140.pdb /Fobuild\obj\ /Fe:build\tests\NativeBenchmarkProof.exe tests\NativeBenchmarkProof.c >nul
if %errorlevel% neq 0 (
    echo Compilation of native benchmark failed.
    exit /b 1
)

cl.exe /O2 /Oi /Ot /arch:AVX2 /fp:fast /DNDEBUG /W3 /Fdbuild\vc140.pdb /Fobuild\obj\ /Fe:build\tests\NativePiProof.exe tests\NativePiProof.c >nul
if %errorlevel% neq 0 (
    echo Compilation of native Pi benchmark failed.
    exit /b 1
)

echo.
echo Running native compiled baseline...
echo.
build\tests\NativeBenchmarkProof.exe
if %errorlevel% neq 0 exit /b 1

echo.
echo Running AKS runtime empirical proof...
echo.
build\aks.exe run --jit tests\TestSpeedProof.aks
if %errorlevel% neq 0 exit /b 1

echo.
echo Running billion-value Pi benchmark...
echo.
build\tests\NativePiProof.exe
build\aks.exe run tests\TestPiProof.aks
if %errorlevel% neq 0 exit /b 1

echo.
echo Benchmark proof execution completed successfully.
