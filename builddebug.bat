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
if not exist build mkdir build
if not exist build\obj mkdir build\obj
set LIBS=user32.lib gdi32.lib shell32.lib ws2_32.lib bcrypt.lib crypt32.lib dbghelp.lib cabinet.lib psapi.lib rpcrt4.lib advapi32.lib iphlpapi.lib winmm.lib dnsapi.lib pdh.lib winhttp.lib
set COMMON_SRCS=src\prelude.c src\prelude_core.c src\prelude_collections.c src\prelude_math.c src\prelude_os.c src\bind.c src\dap.c src\aot.c src\aot_mir.c src\ast.c src\ast_opt.c src\aksmir.c src\compiler.c src\compiler_stmt.c src\compiler_expr.c src\compiler_driver.c
set COMMON_SRCS=%COMMON_SRCS% src\ctfe.c src\module_loader.c src\inferexpr.c src\bytecode_opt.c src\borrowcheck.c src\typecheck.c src\shapes.c src\effects.c src\verifier.c src\reflect.c src\spirvcodegen.c src\mlircodegen.c src\cross.c src\crypto_custom.c src\crypto_custom_ext.c src\jitllvm.c src\jitqbe.c src\jitx64.c src\jitx64_method.c src\jitarm64.c src\jit_regalloc.c src\learning.c src\lexer.c src\parser.c src\parser_expr.c src\pkg.c src\value.c src\vm.c src\vm_ops.c src\vm_reg.c src\vm_runtime.c src\vm_formats.c src\vm_loader.c src\vm_tasks.c src\vm_jit.c src\vm_sanitizer.c src\stdlib_core.c src\stdlib_collections.c src\stdlib_strings_json.c src\stdlib_math_simd.c src\stdlib_linalg_ode.c src\stdlib_crypto_db.c src\stdlib_db.c src\stdlib_autodiff.c src\stdlib_os.c src\stdlib_os_sys.c src\stdlib_os_ipc.c src\stdlib_os_ext.c src\stdlib_os_ext2.c src\stdlib_net.c src\stdlib_dispatch.c src\typer.c src\staticcodegen.c src\wasmcodegen.c src\nostdcodegen.c src\bench.c src\direct_linker.c src\diagnostic.c src\mir_verify_opt.c src\mir_egraph.c src\mir_autodiff.c src\mir_offload.c src\effect_replay.c src\mir_autopar.c src\mir_telescope.c src\mir_pcc_ct.c src\mir_hybrid_inv.c src\mir_liquid.c src\mir_multiverse.c src\mir_swarm_net.c src\policy_capsule.c src\media_provenance.c src\cap_sandbox.c src\fhe_compute.c src\zk_pq_auth.c src\linear_ledger.c src\crdt_fabric.c src\semantic_bridge.c src\causal_repair.c src\dst_sim.c src\task_teleport.c src\secret_taint.c src\cegis_synth.c src\wcet_verify.c src\simd_dispatch.c src\stdlib_frontier.c src\stdlib_frontier_ext.c src\zkvm_prover.c src\time_travel.c src\choreo.c src\dbsp_zset.c src\dp_privacy.c src\ephemeral_epoch.c src\hot_upgrade.c src\stdlib_frontier_next.c
cl.exe /Zi /W3 /WX /arch:AVX2 /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /c /Fobuild\obj\simd_avx2.obj src\simd_avx2.c
if errorlevel 1 exit /b 1
cl.exe /Zi /W3 /WX /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /MP /utf-8 /Fe:build\aksdebug.exe src\main.c src\cli_commands.c %COMMON_SRCS% build\obj\simd_avx2.obj %LIBS% /link /DEBUG /PDB:build\aksdebug.pdb /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe /Zi /W3 /WX /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /utf-8 /Fe:build\akslsdebug.exe src\lsp.c %COMMON_SRCS% build\obj\simd_avx2.obj %LIBS% /link /DEBUG /PDB:build\akslsdebug.pdb /STACK:16777216
if errorlevel 1 exit /b 1
cl.exe /Zi /W3 /WX /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /utf-8 /Fe:build\aksfmtdebug.exe src\aksfmt.c
if errorlevel 1 exit /b 1
cl.exe /Zi /W3 /WX /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /utf-8 /Fe:build\akslintdebug.exe src\akslint.c
if errorlevel 1 exit /b 1
cl.exe /Zi /W3 /WX /DAKS_BUILD_DLL /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_DEPRECATE /Iinclude /Fdbuild\aksdebug.pdb /Fobuild\obj\ /LD /utf-8 /Fe:build\aksdebug.dll src\aks.c %COMMON_SRCS% build\obj\simd_avx2.obj %LIBS% /link /DEBUG /PDB:build\aksdebug_dll.pdb /IMPLIB:build\aksdebug.lib /STACK:16777216
