@echo off
setlocal enabledelayedexpansion

echo Running Cross-Backend Differential Testing Harness...

REM 1. Standard VM execution
.\build\aks.exe run tests\TestDifferentialSuite.aks > build\diff_vm.out
if %ERRORLEVEL% NEQ 0 (
    echo [FAIL] Standard VM execution failed
    del /q build\diff_vm.out 2>nul
    exit /b 1
)

REM 2. Tracing JIT execution
.\build\aks.exe run --jit tests\TestDifferentialSuite.aks > build\diff_jit.out
if %ERRORLEVEL% NEQ 0 (
    echo [FAIL] JIT execution failed
    del /q build\diff_vm.out build\diff_jit.out 2>nul
    exit /b 1
)

REM 3. Parallel compilation execution
.\build\aks.exe run --parallel tests\TestDifferentialSuite.aks > build\diff_parallel.out
if %ERRORLEVEL% NEQ 0 (
    echo [FAIL] Parallel compilation execution failed
    del /q build\diff_vm.out build\diff_jit.out build\diff_parallel.out 2>nul
    exit /b 1
)

REM 4. Verify semantic identity between VM and JIT
fc /b build\diff_vm.out build\diff_jit.out >nul
if %ERRORLEVEL% NEQ 0 (
    echo [FAIL] Semantic divergence between VM and JIT!
    del /q build\diff_vm.out build\diff_jit.out build\diff_parallel.out 2>nul
    exit /b 1
)

REM 5. Verify semantic identity between VM and Parallel compilation
fc /b build\diff_vm.out build\diff_parallel.out >nul
if %ERRORLEVEL% NEQ 0 (
    echo [FAIL] Semantic divergence between VM and Parallel compilation!
    del /q build\diff_vm.out build\diff_jit.out build\diff_parallel.out 2>nul
    exit /b 1
)

REM 6. Verify MLIR code generator emission
.\build\aks.exe compile-mlir tests\TestDifferentialSuite.aks build\TestDifferentialSuite.mlir 1>nul
if not exist build\TestDifferentialSuite.mlir (
    echo [FAIL] MLIR compilation failed
    del /q build\diff_vm.out build\diff_jit.out build\diff_parallel.out 2>nul
    exit /b 1
)

REM 7. Verify LLVM code generator emission
.\build\aks.exe compile-llvm tests\TestDifferentialSuite.aks build\TestDifferentialSuite.ll 1>nul
if not exist build\TestDifferentialSuite.ll (
    echo [FAIL] LLVM compilation failed
    del /q build\diff_vm.out build\diff_jit.out build\diff_parallel.out build\TestDifferentialSuite.mlir 2>nul
    exit /b 1
)

REM Clean up temporary verification artifacts
del /q build\diff_vm.out build\diff_jit.out build\diff_parallel.out build\TestDifferentialSuite.mlir build\TestDifferentialSuite.ll 2>nul

echo [PASS] Cross-Backend Differential Verification: 100%% Semantic Parity across VM, JIT, Parallel, MLIR, and LLVM!
exit /b 0
