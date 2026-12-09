@echo off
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
        echo Warning: cl.exe not found in PATH and Visual Studio 2022/18 was not found in default locations.
    )
)
set CFLAGS=/O2 /Oi /Ot /Ob3 /W3 /WX /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /DAKS_RELEASE_BUILD /DNDEBUG /fp:precise /GS /Iinclude /Fdbuild\vc140.pdb /MP /utf-8
set LIBS=user32.lib gdi32.lib shell32.lib ws2_32.lib bcrypt.lib crypt32.lib dbghelp.lib cabinet.lib psapi.lib rpcrt4.lib advapi32.lib iphlpapi.lib winmm.lib dnsapi.lib pdh.lib winhttp.lib
if not exist build mkdir build
if not exist build\obj mkdir build\obj
if not exist build\tests mkdir build\tests

setlocal enabledelayedexpansion
type nul > build\common_srcs.rsp
type nul > build\common_objs.rsp
for /f "usebackq eol=# tokens=*" %%F in ("build_sources.manifest") do (
    set "S=%%F"
    if not "!S!"=="" (
        set "S=!S:/=\!"
        if /i not "!S!"=="src\simd_avx2.c" (
            echo !S!>> build\common_srcs.rsp
        )
        for %%O in ("!S!") do (
            echo build\obj\%%~nO.obj>> build\common_objs.rsp
        )
    )
)
endlocal

echo Compiling shared runtime objects...
cl.exe %CFLAGS% /c /Fobuild\obj\ @build\common_srcs.rsp
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /arch:AVX2 /c /Fobuild\obj\ src\simd_avx2.c
if errorlevel 1 exit /b 1

echo Linking build\aks.exe...
cl.exe %CFLAGS% /Zi /Fobuild\obj\ /Fe:build\aks.exe src\main.c src\cli_commands.c @build\common_objs.rsp %LIBS% /link /DEBUG /PDB:build\aks.pdb /STACK:16777216
if errorlevel 1 exit /b 1

echo Linking build\aksls.exe...
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\aksls.exe src\lsp.c @build\common_objs.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1

echo Building build\aksfmt.exe...
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\aksfmt.exe src\aksfmt.c
if errorlevel 1 exit /b 1

echo Building build\akslint.exe...
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\akslint.exe src\akslint.c
if errorlevel 1 exit /b 1

echo Linking build\aks.dll...
cl.exe %CFLAGS% /DAKS_BUILD_DLL /Fobuild\obj\ /Fe:build\aks.dll /LD src\aks.c @build\common_objs.rsp %LIBS% /link /IMPLIB:build\aks.lib /STACK:16777216
if errorlevel 1 exit /b 1
copy /y build\aks.dll build\tests\aks.dll >nul

echo Building test helpers...
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\TestEmbed.exe tests\TestEmbed.c build\aks.lib /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\TestPythonDllTest.exe tests\TestPythonDllTest.c /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\TestProtocols.exe tests\TestProtocols.c ws2_32.lib /link /STACK:16777216
if errorlevel 1 exit /b 1

echo Linking test suites...
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\BorrowCheckerTests.exe tests\BorrowCheckerTests.c @build\common_objs.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\TypeSystemTests.exe tests\TypeSystemTests.c @build\common_objs.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\PerformanceTests.exe tests\PerformanceTests.c @build\common_objs.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\NativeBenchmarkProof.exe tests\NativeBenchmarkProof.c
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\NativePiProof.exe tests\NativePiProof.c
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\IndustryBenchmarksNative.exe tests\IndustryBenchmarksNative.c
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\StdlibTests.exe tests\StdlibTests.c @build\common_objs.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\EcosystemTests.exe tests\EcosystemTests.c @build\common_objs.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\UniqueFeaturesTests.exe tests\UniqueFeaturesTests.c @build\common_objs.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\StaticModeTests.exe tests\StaticModeTests.c @build\common_objs.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\DiffOracleTests.exe tests\DiffOracleTests.c @build\common_objs.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\FuzzTargets.exe tests\FuzzTargets.c @build\common_objs.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
echo Build completed successfully.

