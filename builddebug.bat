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
if not exist build mkdir build
if not exist build\obj mkdir build\obj
set LIBS=user32.lib gdi32.lib shell32.lib ws2_32.lib bcrypt.lib crypt32.lib dbghelp.lib cabinet.lib psapi.lib rpcrt4.lib advapi32.lib iphlpapi.lib winmm.lib dnsapi.lib pdh.lib winhttp.lib

setlocal enabledelayedexpansion
type nul > build\common_srcs_dbg.rsp
type nul > build\common_objs_dbg.rsp
for /f "usebackq eol=# tokens=*" %%F in ("build_sources.manifest") do (
    set "S=%%F"
    if not "!S!"=="" (
        set "S=!S:/=\!"
        if /i not "!S!"=="src\simd_avx2.c" (
            echo !S!>> build\common_srcs_dbg.rsp
        )
        for %%O in ("!S!") do (
            echo build\obj\%%~nO.obj>> build\common_objs_dbg.rsp
        )
    )
)
endlocal

cl.exe /Od /Zi /W3 /WX /arch:AVX2 /DAKS_DEBUG_BUILD /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /c /Fobuild\obj\simd_avx2.obj src\simd_avx2.c
if errorlevel 1 exit /b 1
cl.exe /Od /Zi /W3 /WX /DAKS_DEBUG_BUILD /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /c /Fobuild\obj\ /MP /utf-8 @build\common_srcs_dbg.rsp
if errorlevel 1 exit /b 1
cl.exe /Od /Zi /W3 /WX /DAKS_DEBUG_BUILD /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /utf-8 /Fe:build\aksdebug.exe src\main.c src\cli_commands.c @build\common_objs_dbg.rsp %LIBS% /link /DEBUG /PDB:build\aksdebug.pdb /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe /Od /Zi /W3 /WX /DAKS_DEBUG_BUILD /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /utf-8 /Fe:build\akslsdebug.exe src\lsp.c @build\common_objs_dbg.rsp %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe /Od /Zi /W3 /WX /DAKS_DEBUG_BUILD /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /utf-8 /Fe:build\aksfmtdebug.exe src\aksfmt.c
if errorlevel 1 exit /b 1
cl.exe /Od /Zi /W3 /WX /DAKS_DEBUG_BUILD /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /utf-8 /Fe:build\akslintdebug.exe src\akslint.c
if errorlevel 1 exit /b 1
cl.exe /Od /Zi /W3 /WX /DAKS_DEBUG_BUILD /DAKS_BUILD_DLL /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /LD /utf-8 /Fe:build\aksdebug.dll src\aks.c @build\common_objs_dbg.rsp %LIBS% /link /DEBUG /PDB:build\aksdebug_dll.pdb /IMPLIB:build\aksdebug.lib /STACK:16777216
