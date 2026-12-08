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
set COMMON_SRCS=src\prelude.c src\prelude_core.c src\prelude_collections.c src\prelude_math.c src\prelude_os.c src\bind.c src\dap.c src\aot.c src\aot_mir.c src\ast.c src\ast_opt.c src\aksmir.c src\compiler.c src\compiler_stmt.c src\compiler_expr.c src\compiler_driver.c
set COMMON_SRCS=%COMMON_SRCS% src\ctfe.c src\module_loader.c src\inferexpr.c src\bytecode_opt.c src\borrowcheck.c src\typecheck.c src\shapes.c src\effects.c src\verifier.c src\reflect.c src\spirvcodegen.c src\mlircodegen.c src\cross.c src\crypto_custom.c src\crypto_custom_ext.c src\jitllvm.c src\jitqbe.c src\jitx64.c src\jitx64_method.c src\jitarm64.c src\jit_regalloc.c src\learning.c src\lexer.c src\parser.c src\parser_expr.c src\pkg.c src\value.c src\vm.c src\vm_ops.c src\vm_reg.c src\vm_runtime.c src\vm_formats.c src\vm_loader.c src\vm_tasks.c src\vm_jit.c src\vm_sanitizer.c src\stdlib_core.c src\stdlib_collections.c src\stdlib_strings_json.c src\stdlib_math_simd.c src\stdlib_linalg_ode.c src\stdlib_crypto_db.c src\stdlib_db.c src\stdlib_autodiff.c src\stdlib_os.c src\stdlib_os_sys.c src\stdlib_os_ipc.c src\stdlib_os_ext.c src\stdlib_os_ext2.c src\stdlib_net.c src\stdlib_dispatch.c src\typer.c src\staticcodegen.c src\wasmcodegen.c src\nostdcodegen.c src\bench.c src\direct_linker.c src\diagnostic.c src\mir_verify_opt.c src\mir_egraph.c src\mir_autodiff.c src\mir_offload.c src\effect_replay.c src\mir_autopar.c src\mir_telescope.c src\mir_pcc_ct.c src\mir_hybrid_inv.c src\mir_liquid.c src\mir_multiverse.c src\mir_swarm_net.c src\policy_capsule.c src\media_provenance.c src\cap_sandbox.c src\fhe_compute.c src\zk_pq_auth.c src\linear_ledger.c src\crdt_fabric.c src\semantic_bridge.c src\causal_repair.c src\dst_sim.c src\task_teleport.c src\secret_taint.c src\cegis_synth.c src\wcet_verify.c src\simd_dispatch.c src\stdlib_frontier.c src\stdlib_frontier_ext.c src\zkvm_prover.c src\time_travel.c src\choreo.c src\dbsp_zset.c src\dp_privacy.c src\ephemeral_epoch.c src\hot_upgrade.c src\stdlib_frontier_next.c
set COMMON_OBJS=build\obj\prelude.obj build\obj\prelude_core.obj build\obj\prelude_collections.obj build\obj\prelude_math.obj build\obj\prelude_os.obj build\obj\bind.obj build\obj\dap.obj build\obj\aot.obj build\obj\aot_mir.obj build\obj\ast.obj build\obj\ast_opt.obj build\obj\aksmir.obj build\obj\compiler.obj build\obj\compiler_stmt.obj build\obj\compiler_expr.obj build\obj\compiler_driver.obj
set COMMON_OBJS=%COMMON_OBJS% build\obj\ctfe.obj build\obj\module_loader.obj build\obj\inferexpr.obj build\obj\bytecode_opt.obj build\obj\borrowcheck.obj build\obj\typecheck.obj build\obj\shapes.obj build\obj\effects.obj build\obj\verifier.obj build\obj\reflect.obj build\obj\spirvcodegen.obj build\obj\mlircodegen.obj build\obj\cross.obj build\obj\crypto_custom.obj build\obj\crypto_custom_ext.obj build\obj\jitllvm.obj build\obj\jitqbe.obj build\obj\jitx64.obj build\obj\jitx64_method.obj build\obj\jitarm64.obj build\obj\jit_regalloc.obj build\obj\learning.obj build\obj\lexer.obj build\obj\parser.obj build\obj\parser_expr.obj build\obj\pkg.obj build\obj\value.obj build\obj\vm.obj build\obj\vm_ops.obj build\obj\vm_reg.obj build\obj\vm_runtime.obj build\obj\vm_formats.obj build\obj\vm_loader.obj build\obj\vm_tasks.obj build\obj\vm_jit.obj build\obj\vm_sanitizer.obj build\obj\stdlib_core.obj build\obj\stdlib_collections.obj build\obj\stdlib_strings_json.obj build\obj\stdlib_math_simd.obj build\obj\stdlib_linalg_ode.obj build\obj\stdlib_crypto_db.obj build\obj\stdlib_db.obj build\obj\stdlib_autodiff.obj build\obj\stdlib_os.obj build\obj\stdlib_os_sys.obj build\obj\stdlib_os_ipc.obj build\obj\stdlib_os_ext.obj build\obj\stdlib_os_ext2.obj build\obj\stdlib_net.obj build\obj\stdlib_dispatch.obj build\obj\typer.obj build\obj\staticcodegen.obj build\obj\wasmcodegen.obj build\obj\nostdcodegen.obj build\obj\bench.obj build\obj\direct_linker.obj build\obj\diagnostic.obj build\obj\mir_verify_opt.obj build\obj\mir_egraph.obj build\obj\mir_autodiff.obj build\obj\mir_offload.obj build\obj\effect_replay.obj build\obj\mir_autopar.obj build\obj\mir_telescope.obj build\obj\mir_pcc_ct.obj build\obj\mir_hybrid_inv.obj build\obj\mir_liquid.obj build\obj\mir_multiverse.obj build\obj\mir_swarm_net.obj build\obj\policy_capsule.obj build\obj\media_provenance.obj build\obj\cap_sandbox.obj build\obj\fhe_compute.obj build\obj\zk_pq_auth.obj build\obj\linear_ledger.obj build\obj\crdt_fabric.obj build\obj\semantic_bridge.obj build\obj\causal_repair.obj build\obj\dst_sim.obj build\obj\task_teleport.obj build\obj\secret_taint.obj build\obj\cegis_synth.obj build\obj\wcet_verify.obj build\obj\simd_dispatch.obj build\obj\simd_avx2.obj build\obj\stdlib_frontier.obj build\obj\stdlib_frontier_ext.obj build\obj\zkvm_prover.obj build\obj\time_travel.obj build\obj\choreo.obj build\obj\dbsp_zset.obj build\obj\dp_privacy.obj build\obj\ephemeral_epoch.obj build\obj\hot_upgrade.obj build\obj\stdlib_frontier_next.obj

if not exist build mkdir build
if not exist build\obj mkdir build\obj
if not exist build\tests mkdir build\tests

echo Compiling shared runtime objects...
cl.exe %CFLAGS% /c /Fobuild\obj\ %COMMON_SRCS%
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /arch:AVX2 /c /Fobuild\obj\ src\simd_avx2.c
if errorlevel 1 exit /b 1

echo Linking build\aks.exe...
cl.exe %CFLAGS% /Zi /Fobuild\obj\ /Fe:build\aks.exe src\main.c src\cli_commands.c %COMMON_OBJS% %LIBS% /link /DEBUG /PDB:build\aks.pdb /STACK:16777216
if errorlevel 1 exit /b 1

echo Linking build\aksls.exe...
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\aksls.exe src\lsp.c %COMMON_OBJS% %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1

echo Building build\aksfmt.exe...
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\aksfmt.exe src\aksfmt.c
if errorlevel 1 exit /b 1

echo Building build\akslint.exe...
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\akslint.exe src\akslint.c
if errorlevel 1 exit /b 1

echo Linking build\aks.dll...
cl.exe %CFLAGS% /DAKS_BUILD_DLL /Fobuild\obj\ /Fe:build\aks.dll /LD src\aks.c %COMMON_OBJS% %LIBS% /link /IMPLIB:build\aks.lib /STACK:16777216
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
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\BorrowCheckerTests.exe tests\BorrowCheckerTests.c %COMMON_OBJS% %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\TypeSystemTests.exe tests\TypeSystemTests.c %COMMON_OBJS% %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\PerformanceTests.exe tests\PerformanceTests.c %COMMON_OBJS% %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\NativeBenchmarkProof.exe tests\NativeBenchmarkProof.c
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\NativePiProof.exe tests\NativePiProof.c
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\IndustryBenchmarksNative.exe tests\IndustryBenchmarksNative.c
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\StdlibTests.exe tests\StdlibTests.c %COMMON_OBJS% %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\EcosystemTests.exe tests\EcosystemTests.c %COMMON_OBJS% %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\UniqueFeaturesTests.exe tests\UniqueFeaturesTests.c %COMMON_OBJS% %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\StaticModeTests.exe tests\StaticModeTests.c %COMMON_OBJS% %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\DiffOracleTests.exe tests\DiffOracleTests.c %COMMON_OBJS% %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe %CFLAGS% /Fobuild\obj\ /Fe:build\tests\FuzzTargets.exe tests\FuzzTargets.c %COMMON_OBJS% %LIBS% /link /STACK:16777216
if errorlevel 1 exit /b 1
echo Build completed successfully.

