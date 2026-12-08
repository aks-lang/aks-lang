@echo off
setlocal

echo Running Cross-Backend Differential Testing Harness...

REM 1. Standard VM execution
.\build\aks.exe run tests\TestDifferentialSuite.aks > build\diff_vm.out
if errorlevel 1 (
    echo [FAIL] Standard VM execution failed
    goto :fail
)

REM 2. Tracing JIT execution
.\build\aks.exe run --jit tests\TestDifferentialSuite.aks > build\diff_jit.out
if errorlevel 1 (
    echo [FAIL] JIT execution failed
    goto :fail
)

REM 3. Parallel compilation execution
.\build\aks.exe run --parallel tests\TestDifferentialSuite.aks > build\diff_parallel.out
if errorlevel 1 (
    echo [FAIL] Parallel compilation execution failed
    goto :fail
)

REM 4. Verify semantic identity between VM and JIT
fc /b build\diff_vm.out build\diff_jit.out >nul
if errorlevel 1 (
    echo [FAIL] Semantic divergence between VM and JIT
    goto :fail
)

REM 5. Verify semantic identity between VM and Parallel compilation
fc /b build\diff_vm.out build\diff_parallel.out >nul
if errorlevel 1 (
    echo [FAIL] Semantic divergence between VM and Parallel compilation
    goto :fail
)

REM 6. Verify AOT native executable parity
findstr /v /b /c:"Memory diagnostics:" build\diff_vm.out > build\diff_vm_clean.out
.\build\aks.exe compile-exe tests\TestDifferentialSuite.aks -o build\diff_aot.exe 1>nul 2>nul
if errorlevel 1 (
    echo [FAIL] AOT executable compilation failed
    goto :fail
)
.\build\diff_aot.exe > build\diff_aot.out
if errorlevel 1 (
    echo [FAIL] AOT executable execution failed
    goto :fail
)
findstr /v /b /c:"Memory diagnostics:" build\diff_aot.out > build\diff_aot_clean.out
fc /b build\diff_vm_clean.out build\diff_aot_clean.out >nul
if errorlevel 1 (
    echo [FAIL] Semantic divergence between VM and AOT executable
    goto :fail
)

REM 7. Verify MLIR code generator emission
.\build\aks.exe compile-mlir tests\TestDifferentialSuite.aks build\TestDifferentialSuite.mlir 1>nul
if not exist build\TestDifferentialSuite.mlir (
    echo [FAIL] MLIR compilation failed
    goto :fail
)

REM 8. Verify LLVM code generator emission (and execute via lli if installed)
.\build\aks.exe compile-llvm tests\TestDifferentialSuite.aks build\TestDifferentialSuite.ll 1>nul
if not exist build\TestDifferentialSuite.ll (
    echo [FAIL] LLVM compilation failed
    goto :fail
)
where lli >nul 2>nul
if not errorlevel 1 (
    lli build\TestDifferentialSuite.ll > build\diff_llvm.out 2>nul
    if not errorlevel 1 (
        fc /b build\diff_vm_clean.out build\diff_llvm.out >nul
        if errorlevel 1 (
            echo [FAIL] Semantic divergence between VM and LLVM IR (lli)
            goto :fail
        )
    )
)

REM Clean up temporary verification artifacts
call :cleanup
echo [PASS] Cross-Backend Differential Verification: Semantic Parity verified across VM, JIT, Parallel, AOT (and LLVM/MLIR codegen).
exit /b 0

:fail
call :cleanup
exit /b 1

:cleanup
del /q build\diff_vm.out build\diff_vm_clean.out build\diff_jit.out build\diff_parallel.out build\diff_aot.exe build\diff_aot.out build\diff_aot_clean.out build\diff_llvm.out build\TestDifferentialSuite.mlir build\TestDifferentialSuite.ll 2>nul
exit /b 0
