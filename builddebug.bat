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
        echo Warning: cl.exe not found in PATH and Visual Studio was not found in default locations.
    )
)
if not exist build\obj mkdir build\obj
cl.exe /Zi /arch:AVX2 /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /Fe:build\aksdebug.exe src\main.c src\cli_commands.c src\prelude.c src\bind.c src\dap.c src\aot.c src\aot_mir.c src\ast.c src\ast_opt.c src\compiler.c src\compiler_stmt.c src\compiler_expr.c src\compiler_driver.c src\ctfe.c src\module_loader.c src\inferexpr.c src\cross.c src\crypto_custom.c src\crypto_custom_ext.c src\jitllvm.c src\jitqbe.c src\jitx64.c src\jitx64_method.c src\jitarm64.c src\jit_regalloc.c src\learning.c src\lexer.c src\parser.c src\parser_expr.c src\pkg.c src\value.c src\vm.c src\vm_ops.c src\vm_reg.c src\vm_runtime.c src\vm_formats.c src\vm_loader.c src\vm_tasks.c src\vm_jit.c src\vm_sanitizer.c src\stdlib_core.c src\stdlib_collections.c src\stdlib_strings_json.c src\stdlib_math_simd.c src\stdlib_linalg_ode.c user32.lib gdi32.lib shell32.lib ws2_32.lib bcrypt.lib crypt32.lib /link /DEBUG /PDB:build\aksdebug.pdb /STACK:16777216
