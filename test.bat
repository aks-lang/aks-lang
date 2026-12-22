@echo off
if exist .akscache rmdir /s /q .akscache

echo Building compiler
call build.bat
if %errorlevel% neq 0 (
    echo Build failed!
    exit /b 1
)

echo Running tests
build\aks.exe run tests\TestNullPtr.aks || exit /b 1
build\aks.exe run tests\TestBounds.aks || exit /b 1
build\aks.exe run --no-bounds-check tests\TestBounds.aks || exit /b 1
build\aks.exe run tests\TestOverflow.aks || exit /b 1
build\aks.exe run --strict-overflow tests\TestOverflow.aks 2>nul && (echo FAIL: expected overflow error & exit /b 1)
build\aks.exe run tests\TestUaf.aks || exit /b 1
build\aks.exe run tests\TestTypeError.aks 2>nul && (echo FAIL: expected type error & exit /b 1)
build\aks.exe run --immutable-by-default tests\TestConstError.aks 2>nul && (echo FAIL: expected const error & exit /b 1)
build\aks.exe run tests\TestBorrowError.aks 2>nul && (echo FAIL: expected borrow error & exit /b 1)
build\aks.exe run tests\TestStaticRecursion.aks 2>nul && (echo FAIL: expected recursion error & exit /b 1)
ver > nul
build\aks.exe run tests\TestOpts.aks || exit /b 1
build\aks.exe run tests\TestRaii.aks || exit /b 1
build\aks.exe run tests\SecurityTest.aks || exit /b 1
build\aks.exe run tests\PlatformTest.aks || exit /b 1
build\aks.exe run tests\TestCollections.aks || exit /b 1
build\aks.exe run tests\TestCrypto.aks || exit /b 1
build\aks.exe run tests\TestSerialization.aks || exit /b 1
build\aks.exe run tests\TestStringUnicode.aks || exit /b 1
build\aks.exe run tests\TestNewFeatures.aks || exit /b 1
build\aks.exe run tests\TestSimdSwizzle.aks || exit /b 1
build\aks.exe run tests\TestPhysicalUnits.aks || exit /b 1
build\aks.exe run tests\TestActorModel.aks || exit /b 1
build\aks.exe run tests\TestAutoDiff.aks || exit /b 1
build\aks.exe run tests\TestMatrixDualDeepSuite.aks || exit /b 1
build\aks.exe run tests\TestContractsVerified.aks || exit /b 1
build\aks.exe run tests\TestAlgebraicEffects.aks || exit /b 1
build\aks.exe run --jit tests\TestJitHotLoop.aks || exit /b 1
build\aks.exe run --jit tests\TestJitRegisterHotLoop.aks || exit /b 1
build\tests\NativeBenchmarkProof.exe || exit /b 1
build\aks.exe run --jit tests\TestSpeedProof.aks || exit /b 1
build\tests\NativePiProof.exe || exit /b 1
build\aks.exe run tests\TestPiProof.aks || exit /b 1
build\tests\IndustryBenchmarksNative.exe || exit /b 1
build\aks.exe run tests\IndustryBenchmarks.aks || exit /b 1
build\aks.exe run --parallel tests\TestParallelCompilation.aks || exit /b 1
build\aks.exe run tests\TestReverseModeAutodiff.aks || exit /b 1
build\aks.exe run tests\TestTensorAutodiff.aks || exit /b 1
build\aks.exe run tests\TestStructuredConcurrency.aks || exit /b 1
build\aks.exe run tests\TestSupervisedActors.aks || exit /b 1
build\aks.exe run tests\TestRegionSafety.aks || exit /b 1
build\aks.exe run tests\TestComptimeExecution.aks || exit /b 1
build\aks.exe run --jit tests\TestJitOsrRegAlloc.aks || exit /b 1
build\aks.exe run tests\TestModuleTopologicalSort.aks || exit /b 1
build\aks.exe run tests\TestSimdVec8i.aks || exit /b 1
build\aks.exe run tests\TestFileLock.aks || exit /b 1
build\aks.exe run tests\TestSystemDisplay.aks || exit /b 1
build\aks.exe run tests\TestLockFreeQueue.aks || exit /b 1
build\aks.exe run tests\TestSoftwareTransactionalMemory.aks || exit /b 1
build\aks.exe run tests\TestScientificOdeSuite.aks || exit /b 1
build\aks.exe run tests\TestPhase8Enhancements.aks || exit /b 1
build\aks.exe run tests\TestSlicingAndRawStrings.aks || exit /b 1
build\aks.exe run tests\TestLoopDestructuringAndPathPkg.aks || exit /b 1
build\aks.exe test tests\TestLoopDestructuringAndPathPkg.aks || exit /b 1
build\aks.exe run tests\TestFastBmi2.aks || exit /b 1
build\aks.exe run tests\TestSimdStringMatch.aks || exit /b 1
build\aks.exe run tests\TestSparseFile.aks || exit /b 1
build\aks.exe run tests\TestHardLink.aks || exit /b 1
build\aks.exe run tests\TestLanguageImprovements.aks || exit /b 1
build\aks.exe test tests\TestLanguageImprovements.aks || exit /b 1
build\aks.exe run tests\TestGenerics.aks || exit /b 1
build\aks.exe test tests\TestGenerics.aks || exit /b 1
build\aks.exe run tests\TestComptimeTypelevel.aks || exit /b 1
build\aks.exe test tests\TestComptimeTypelevel.aks || exit /b 1
build\aks.exe run tests\TestSqlite.aks || exit /b 1
build\aks.exe test tests\TestSqlite.aks || exit /b 1
build\aks.exe run tests\TestFnPatternDestructuring.aks || exit /b 1
build\aks.exe test tests\TestFnPatternDestructuring.aks || exit /b 1
build\aks.exe run tests\TestCHeaderImport.aks || exit /b 1
if exist tests\c_math_helpers.h.aks exit /b 1
build\aks.exe compile-exe tests\TestCHeaderImport.aks -o build\test_cheader_aot.exe || exit /b 1
build\test_cheader_aot.exe || exit /b 1
del /f /q build\test_cheader_aot.exe 2>nul
build\aks.exe compile-llvm tests\TestCHeaderImport.aks -o build\test_cheader.ll || exit /b 1
del /f /q build\test_cheader.ll 2>nul
if exist tests\c_math_helpers.h.aks exit /b 1
build\aks.exe run tests\TestDynTraits.aks || exit /b 1
build\aks.exe test tests\TestDynTraits.aks || exit /b 1
build\aks.exe run --sanitize=address,thread tests\TestSanitizers.aks || exit /b 1
build\aks.exe run --no-bounds-check --sanitize=address tests\TestFailSanitizerOob.aks 2>nul && exit /b 1
build\aks.exe run --no-borrow-check --sanitize=address tests\TestFailSanitizerUaf.aks 2>nul && exit /b 1
build\aks.exe run --sanitize=thread tests\TestFailSanitizerRace.aks 2>nul && exit /b 1
build\aks.exe compile-exe tests\TestComptimeExecution.aks -o build\test_standalone.exe || exit /b 1
build\test_standalone.exe || exit /b 1
del /f /q build\test_standalone.exe 2>nul

echo Running Cross-Backend Differential Verification
call tests\TestDifferential.bat || exit /b 1

echo Running strict type tests
build\aks.exe run --strict-types tests\TestStrict.aks || exit /b 1
build\aks.exe run --strict-types tests\TestStrictFail.aks 2>nul && (echo FAIL: expected strict failure & exit /b 1)
build\aks.exe run --strict-types tests\TestAdvancedTypes.aks || exit /b 1
build\aks.exe run --incremental tests\TestIncrementalTyping.aks || exit /b 1
build\aks.exe run --strict-types tests\TestFailOpaque.aks 2>nul && exit /b 1
build\aks.exe run --strict-types tests\TestFailRefine.aks 2>nul && exit /b 1
build\aks.exe run --strict-types tests\TestFailArray.aks 2>nul && exit /b 1
build\aks.exe run --strict-types tests\TestFailEffect.aks 2>nul && exit /b 1
build\aks.exe run --strict-types tests\TestDynTraits.aks || exit /b 1
build\aks.exe run --strict-types tests\TestFailDynTrait.aks 2>nul && exit /b 1
build\aks.exe run --strict-types tests\TestErrorRecovery.aks 2>nul && (echo FAIL: expected recovery errors & exit /b 1)
ver > nul

echo Running package tests
call tests\PackagingTest.bat || exit /b 1

echo Running tools tests
call tests\TestTools.bat || exit /b 1

echo Running MIR Optimization and Runtime Verification Tests
build\tests\BorrowCheckerTests.exe || exit /b 1
build\tests\TypeSystemTests.exe || exit /b 1
build\tests\StdlibTests.exe || exit /b 1
build\tests\EcosystemTests.exe || exit /b 1
build\tests\UniqueFeaturesTests.exe || exit /b 1
build\tests\StaticModeTests.exe || exit /b 1
build\tests\DiffOracleTests.exe || exit /b 1
build\tests\FuzzTargets.exe || exit /b 1
build\aks.exe run tests\ConformanceSuite.aks || exit /b 1
build\aks.exe run tests\TestMirPasses.aks || exit /b 1
build\aks.exe egraph tests\TestMirPasses.aks || exit /b 1
build\aks.exe inverse tests\TestMirPasses.aks --fn quad_fn --target 25.0 --init 3.0,1.0 || exit /b 1
build\aks.exe offload tests\TestMirPasses.aks --fn loop_kernel -o build\test_mir.spv || exit /b 1
del /f /q build\test_mir.spv 2>nul
build\aks.exe run tests\TestMirRuntimeAdv.aks || exit /b 1
del /f /q build\test_adv.akspcc 2>nul
build\aks.exe run tests\TestSecurityAndMeshSuite.aks || exit /b 1
build\aks.exe run tests\TestSecBinTriage.aks || exit /b 1
build\aks.exe test tests\TestSecBinTriage.aks || exit /b 1
build\aks.exe --lockdown --allow-read=tests run tests\TestScopedSandbox.aks || exit /b 1
build\aks.exe --lockdown --allow-read=. --allow-write=. run tests\TestPcapAudit.aks || exit /b 1
build\aks.exe run tests\TestFuzzParser.aks || exit /b 1
build\aks.exe test tests\TestFuzzParser.aks || exit /b 1
build\aks.exe run tests\TestSecReAndProto.aks || exit /b 1
build\aks.exe test tests\TestSecReAndProto.aks || exit /b 1
build\aks.exe run tests\TestAdvancedSystemsSuite.aks || exit /b 1
build\aks.exe run tests\TestRuntimeSystemsSuite.aks || exit /b 1
build\aks.exe run tests\TestVerificationSuite.aks || exit /b 1
build\aks.exe run tests\TestTimeTravel.aks || exit /b 1
build\aks.exe telescope tests\TestMirPasses.aks || exit /b 1
build\aks.exe pcc-emit tests\TestMirPasses.aks -o build\test_cli.akspcc || exit /b 1
build\aks.exe pcc-verify tests\TestMirPasses.aks build\test_cli.akspcc || exit /b 1
del /f /q build\test_cli.akspcc 2>nul

echo Running Editor Protocol tests (LSP and DAP)
build\tests\TestProtocols.exe || exit /b 1

del /f /q akscoredump.json 2>nul
del /f /q jittrace*.* 2>nul
del /f /q compilejit_*.* 2>nul
del /f /q jitloop*.* 2>nul
del /f /q outtarget.c.map 2>nul
del /f /q tests\NativeBenchmarkProof.exe 2>nul
del /f /q tests\NativeBenchmarkProof.obj 2>nul
del /f /q *.svg 2>nul
del /f /q tests\*.svg 2>nul
rd /s /q LibraryTestDir 2>nul
rd /s /q templibrarydir 2>nul

echo All tests completed.
