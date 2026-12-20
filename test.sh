#!/usr/bin/env bash
set -euo pipefail

rm -rf .akscache

echo "Building compiler (POSIX)..."
bash build.sh

echo "Running core VM & compiler tests..."
./build/aks run tests/testNullPtr.aks
./build/aks run tests/testBounds.aks
./build/aks run --no-bounds-check tests/testBounds.aks
./build/aks run tests/testOverflow.aks
! ./build/aks run --strict-overflow tests/testOverflow.aks >/dev/null 2>&1
./build/aks run tests/testUaf.aks
! ./build/aks run tests/testTypeError.aks >/dev/null 2>&1
! ./build/aks run --immutable-by-default tests/testConstError.aks >/dev/null 2>&1
! ./build/aks run tests/testBorrowError.aks >/dev/null 2>&1
! ./build/aks run tests/testStaticRecursion.aks >/dev/null 2>&1
./build/aks run tests/testopts.aks
./build/aks run tests/testRaii.aks
./build/aks run tests/securityTest.aks
./build/aks run tests/platformTest.aks
./build/aks run tests/testCollections.aks
./build/aks run tests/testCrypto.aks
./build/aks run tests/testSerialization.aks
./build/aks run tests/testStringUnicode.aks
./build/aks run tests/testNewFeatures.aks
./build/aks run tests/TestSimdSwizzle.aks
./build/aks run tests/TestPhysicalUnits.aks
./build/aks run tests/TestActorModel.aks
./build/aks run tests/TestAutoDiff.aks
./build/aks run tests/TestMatrixDualDeepSuite.aks
./build/aks run tests/TestContractsVerified.aks
./build/aks run tests/TestAlgebraicEffects.aks
./build/aks run --jit tests/TestJitHotLoop.aks
./build/aks run --jit tests/TestJitRegisterHotLoop.aks
./build/aks run --parallel tests/TestParallelCompilation.aks
./build/aks run tests/TestReverseModeAutodiff.aks
./build/aks run tests/TestTensorAutodiff.aks
./build/aks run tests/TestStructuredConcurrency.aks
./build/aks run tests/TestSupervisedActors.aks
./build/aks run tests/TestRegionSafety.aks
./build/aks run tests/TestComptimeExecution.aks
./build/aks run --jit tests/TestJitOsrRegAlloc.aks
./build/aks run tests/TestModuleTopologicalSort.aks
./build/aks run tests/TestSimdVec8i.aks
./build/aks run tests/TestFileLock.aks
./build/aks run tests/TestSystemDisplay.aks
./build/aks run tests/TestLockFreeQueue.aks
./build/aks run tests/TestSoftwareTransactionalMemory.aks
./build/aks run tests/TestScientificOdeSuite.aks
./build/aks run tests/TestPhase8Enhancements.aks
./build/aks run tests/TestSlicingAndRawStrings.aks
./build/aks run tests/TestLoopDestructuringAndPathPkg.aks
./build/aks test tests/TestLoopDestructuringAndPathPkg.aks
./build/aks run tests/TestFastBmi2.aks
./build/aks run tests/TestSimdStringMatch.aks
./build/aks run tests/TestSparseFile.aks
./build/aks run tests/TestHardLink.aks
./build/aks run tests/TestEntropyPool.aks
./build/aks run tests/TestReadWriteLock.aks
./build/aks run tests/TestThreadBarrier.aks
./build/aks run tests/TestConditionVariable.aks
./build/aks run tests/TestRawDnsResolver.aks
./build/aks run tests/TestThreadPoolWork.aks
./build/aks run tests/TestThreadPoolTimer.aks
./build/aks run tests/TestNativeNetworkingConcurrencySuite.aks
./build/aks run tests/TestLanguageImprovements.aks
./build/aks test tests/TestLanguageImprovements.aks
./build/aks run tests/TestGenerics.aks
./build/aks test tests/TestGenerics.aks
./build/aks run tests/TestComptimeTypelevel.aks
./build/aks test tests/TestComptimeTypelevel.aks
./build/aks run tests/TestSqlite.aks
./build/aks test tests/TestSqlite.aks
./build/aks run tests/TestFnPatternDestructuring.aks
./build/aks test tests/TestFnPatternDestructuring.aks
./build/aks run tests/TestCHeaderImport.aks
test ! -e tests/c_math_helpers.h.aks
./build/aks compile-exe tests/TestCHeaderImport.aks -o build/test_cheader_aot
./build/test_cheader_aot
rm -f build/test_cheader_aot
./build/aks compile-llvm tests/TestCHeaderImport.aks -o build/test_cheader.ll
rm -f build/test_cheader.ll
test ! -e tests/c_math_helpers.h.aks
./build/aks run tests/TestDynTraits.aks
./build/aks test tests/TestDynTraits.aks
./build/aks run --sanitize=address,thread tests/TestSanitizers.aks
if ./build/aks run --no-bounds-check --sanitize=address tests/TestFailSanitizerOob.aks 2>/dev/null; then
  echo "FAILED: ASan OOB unexpectedly succeeded"
  exit 1
fi
if ./build/aks run --no-borrow-check --sanitize=address tests/TestFailSanitizerUaf.aks 2>/dev/null; then
  echo "FAILED: ASan UAF unexpectedly succeeded"
  exit 1
fi
if ./build/aks run --sanitize=thread tests/TestFailSanitizerRace.aks 2>/dev/null; then
  echo "FAILED: TSan race unexpectedly succeeded"
  exit 1
fi

./build/aks compile-exe tests/TestComptimeExecution.aks -o build/test_standalone
./build/test_standalone
rm -f build/test_standalone

echo "Running Cross-Backend Differential Verification..."
./build/aks run tests/TestDifferentialSuite.aks > build/diff_vm.out
./build/aks run --jit tests/TestDifferentialSuite.aks > build/diff_jit.out
./build/aks run --parallel tests/TestDifferentialSuite.aks > build/diff_parallel.out
cmp -s build/diff_vm.out build/diff_jit.out
cmp -s build/diff_vm.out build/diff_parallel.out
./build/aks compile-exe tests/TestDifferentialSuite.aks -o build/diff_aot >/dev/null 2>&1
if [ -x build/diff_aot ]; then
  ./build/diff_aot > build/diff_aot.out
  grep -v '^Memory diagnostics:' build/diff_aot.out > build/diff_aot_clean.out
  grep -v '^Memory diagnostics:' build/diff_vm.out > build/diff_vm_clean.out
  cmp -s build/diff_vm_clean.out build/diff_aot_clean.out
  rm -f build/diff_aot build/diff_aot.out build/diff_aot_clean.out build/diff_vm_clean.out
fi
./build/aks compile-llvm tests/TestDifferentialSuite.aks build/TestDifferentialSuite.ll
test -f build/TestDifferentialSuite.ll
if command -v lli >/dev/null 2>&1; then
  if lli build/TestDifferentialSuite.ll > build/diff_llvm.out 2>/dev/null; then
    cmp -s build/diff_vm.out build/diff_llvm.out
  fi
  rm -f build/diff_llvm.out
fi
rm -f build/diff_vm.out build/diff_jit.out build/diff_parallel.out build/TestDifferentialSuite.ll
./build/aks compile-mlir tests/TestDifferentialSuite.aks build/TestDifferentialSuite.mlir
test -f build/TestDifferentialSuite.mlir
rm -f build/TestDifferentialSuite.mlir

echo "Running strict type tests..."
./build/aks run --strict-types tests/teststrict.aks
! ./build/aks run --strict-types tests/teststrictfail.aks >/dev/null 2>&1
./build/aks run --strict-types tests/testadvancedtypes.aks
./build/aks run --incremental tests/TestIncrementalTyping.aks
! ./build/aks run --strict-types tests/testfailopaque.aks >/dev/null 2>&1
! ./build/aks run --strict-types tests/testfailrefine.aks >/dev/null 2>&1
! ./build/aks run --strict-types tests/testfailarray.aks >/dev/null 2>&1
! ./build/aks run --strict-types tests/testfaileffect.aks >/dev/null 2>&1
./build/aks run --strict-types tests/TestDynTraits.aks
! ./build/aks run --strict-types tests/TestFailDynTrait.aks >/dev/null 2>&1
! ./build/aks run --strict-types tests/TestErrorRecovery.aks >/dev/null 2>&1

echo "Running package manager tests..."
rm -rf mylib myapp mypathlib mypathapp build/outtarget.c build/outtarget.c.map
./build/aks pkg init mylib >/dev/null
printf '{ "name": "mylib", "version": "1.0.0", "entrypoint": "src/main.aks", "dependencies": {} }\n' > mylib/aks.json
printf 'print("Hello from mylib");\n' > mylib/src/main.aks
(cd mylib && ../build/aks pkg publish >/dev/null)
./build/aks pkg init myapp >/dev/null
printf '{ "name": "myapp", "version": "1.0.0", "entrypoint": "src/main.aks", "dependencies": {} }\n' > myapp/aks.json
(cd myapp && ../build/aks pkg add mylib@^1.0.0 >/dev/null)
(cd myapp && ../build/aks pkg install >/dev/null)
test -f myapp/aks.lock
(cd myapp && ../build/aks pkg verify >/dev/null)
printf 'import "mylib";\nprint("Hello from myapp");\n' > myapp/src/main.aks
(cd myapp && ../build/aks pkg run)
(cd myapp && ../build/aks pkg build --bundle >/dev/null)
test -f myapp/dist/myapp.aks
./build/aks run myapp/dist/myapp.aks
./build/aks compile-aot myapp/dist/myapp.aks build/outtarget.c --target c-code >/dev/null
test -f build/outtarget.c
rm -rf mylib myapp build/outtarget.c build/outtarget.c.map
rm -rf mypathlib mypathapp
./build/aks pkg init mypathlib >/dev/null
printf '{ "name": "mypathlib", "version": "1.0.0", "entrypoint": "src/main.aks", "dependencies": {} }\n' > mypathlib/aks.json
printf 'print("Hello from mypathlib");\n' > mypathlib/src/main.aks
./build/aks pkg init mypathapp >/dev/null
printf '{ "name": "mypathapp", "version": "1.0.0", "entrypoint": "src/main.aks", "dependencies": {} }\n' > mypathapp/aks.json
(cd mypathapp && ../build/aks pkg add path:../mypathlib >/dev/null)
(cd mypathapp && ../build/aks pkg install >/dev/null)
(cd mypathapp && ../build/aks pkg verify >/dev/null)
rm -rf mypathlib mypathapp

echo "Running CLI tools tests..."
printf 'print("toolstest ok");\n' > sample_temp.aks
./build/aks run sample_temp.aks
./build/aks compile sample_temp.aks -o sample_temp.aksb
./build/aks run-bin sample_temp.aksb
./build/aks highlight sample_temp.aks sample_temp.html
printf 'fn greet() { print("hi"); }\n' > sample_doc.aks
./build/aks doc sample_doc.aks sample_doc.md
./build/aks explain "undefined variable" >/dev/null
./build/aks help >/dev/null
rm -f sample_temp.* sample_doc.*

echo "Running MIR Optimization and Runtime Verification Tests..."
./build/aks run tests/TestMirPasses.aks
./build/aks egraph tests/TestMirPasses.aks
./build/aks inverse tests/TestMirPasses.aks --fn quad_fn --target 25.0 --init 3.0,1.0
./build/aks offload tests/TestMirPasses.aks --fn loop_kernel -o build/test_mir.spv
rm -f build/test_mir.spv
./build/aks run tests/TestMirRuntimeAdv.aks
rm -f build/test_adv.akspcc
./build/aks run tests/TestSecurityAndMeshSuite.aks
./build/aks run tests/TestSecBinTriage.aks
./build/aks test tests/TestSecBinTriage.aks
./build/aks --lockdown --allow-read=tests run tests/TestScopedSandbox.aks
./build/aks --lockdown --allow-read=. --allow-write=. run tests/TestPcapAudit.aks
./build/aks run tests/TestCoreSecurity.aks
./build/aks run --jit=x64 tests/TestCoreSecurity.aks

# Verify VM/JIT/compile-exe/AOT security & capability parity
SEC_TD=$(mktemp -d)
cat > "$SEC_TD/leak.aks" << 'EOF'
@secret let api_key = "sk-live-secret";
println(api_key);
EOF
for sec_cmd in "run" "--jit=x64 run"; do
  if ./build/aks $sec_cmd "$SEC_TD/leak.aks" >/dev/null 2>&1; then
    echo "FAILED: @secret leak unexpectedly succeeded in mode: $sec_cmd"
    rm -rf "$SEC_TD"; exit 1
  fi
done
if ./build/aks compile "$SEC_TD/leak.aks" -o "$SEC_TD/leak.aksb" >/dev/null 2>&1; then
  rm -rf "$SEC_TD"; echo "FAILED: @secret leak compiled"; exit 1
fi
if ./build/aks compile-exe "$SEC_TD/leak.aks" "$SEC_TD/leak.exe" >/dev/null 2>&1; then
  rm -rf "$SEC_TD"; echo "FAILED: @secret leak compile-exe"; exit 1
fi
if ./build/aks compile-aot "$SEC_TD/leak.aks" -o "$SEC_TD/leak.aot" >/dev/null 2>&1; then
  rm -rf "$SEC_TD"; echo "FAILED: @secret leak compile-aot"; exit 1
fi

cat > "$SEC_TD/ffi.aks" << 'EOF'
let lib = FFILoad("libc.so.6");
println("loaded:" + str(lib != null));
if (lib != null) {
    FFIFree(lib);
}
EOF
if ./build/aks --lockdown run "$SEC_TD/ffi.aks" >/dev/null 2>&1; then
  rm -rf "$SEC_TD"; echo "FAILED: FFILoad allowed under VM --lockdown"; exit 1
fi
if ./build/aks --lockdown --jit=x64 run "$SEC_TD/ffi.aks" >/dev/null 2>&1; then
  rm -rf "$SEC_TD"; echo "FAILED: FFILoad allowed under JIT --lockdown"; exit 1
fi
./build/aks --lockdown --allow-ffi run "$SEC_TD/ffi.aks" >/dev/null
./build/aks --sandbox compile-exe "$SEC_TD/ffi.aks" "$SEC_TD/sandbox_exe" >/dev/null 2>&1
if "$SEC_TD/sandbox_exe" >/dev/null 2>&1; then
  rm -rf "$SEC_TD"; echo "FAILED: FFILoad allowed under compile-exe --sandbox"; exit 1
fi
./build/aks --lockdown --trace-caps="$SEC_TD/aot_deny.jsonl" compile-aot -o "$SEC_TD/aot_deny" "$SEC_TD/ffi.aks" >/dev/null 2>&1
if "$SEC_TD/aot_deny" >/dev/null 2>&1; then
  rm -rf "$SEC_TD"; echo "FAILED: AOT --lockdown allowed FFILoad"; exit 1
fi
if AKS_CAP_MASK=0x7F "$SEC_TD/aot_deny" >/dev/null 2>&1; then
  rm -rf "$SEC_TD"; echo "FAILED: AOT --lockdown escalated by AKS_CAP_MASK"; exit 1
fi
grep -q '"decision":"deny"' "$SEC_TD/aot_deny.jsonl"

cat > "$SEC_TD/ffi_free_forged.aks" << 'EOF'
FFIFree(0);
EOF
./build/aks --lockdown compile-aot -o "$SEC_TD/aot_free_deny" "$SEC_TD/ffi_free_forged.aks" >/dev/null 2>&1
if "$SEC_TD/aot_free_deny" >/dev/null 2>&1; then
  rm -rf "$SEC_TD"; echo "FAILED: AOT --lockdown allowed FFIFree"; exit 1
fi

./build/aks --lockdown --allow-ffi --trace-caps="$SEC_TD/aot_allow.jsonl" compile-aot -o "$SEC_TD/aot_allow" "$SEC_TD/ffi.aks" >/dev/null 2>&1
"$SEC_TD/aot_allow" | grep -q 'loaded:true'
grep -q '"decision":"allow"' "$SEC_TD/aot_allow.jsonl"

cat > "$SEC_TD/sec_vault.aks" << 'EOF'
@secret let k = "vault_tok_42";
let h = SecretBind(k);
let h2 = SecretBind("vault_tok_42");
println("eq:" + str(SecretVerifyEqual(h, k)) + ":" + str(SecretVerifyEqual(h, h2)) + ":" + str(SecretVerifyEqual(h, "nope")));
let sub = Substring(k, 0, 5);
let h_sub = SecretBind("vault");
println("sub:" + str(SecretVerifyEqual(h_sub, sub)));
println("hash:" + SecretHash(h));
println("strhash:" + SecretHash(k));
println("decl:" + SecretDeclassify(k, "auth_hdr"));
println("destroy:" + str(SecretDestroy(h)) + ":" + str(SecretDestroy(h2)) + ":" + str(SecretDestroy(h_sub)));
EOF
./build/aks run "$SEC_TD/sec_vault.aks" | grep -v '^Memory diagnostics:' > "$SEC_TD/vm_vault.out"
./build/aks compile-aot -o "$SEC_TD/aot_vault" "$SEC_TD/sec_vault.aks" >/dev/null 2>&1
"$SEC_TD/aot_vault" | grep -v '^Memory diagnostics:' > "$SEC_TD/aot_vault.out"
cmp -s "$SEC_TD/vm_vault.out" "$SEC_TD/aot_vault.out"
AKS_CAP_TRACE="$SEC_TD/aot_decl.jsonl" "$SEC_TD/aot_vault" >/dev/null 2>&1
grep -q '"fn":"SecretDeclassify"' "$SEC_TD/aot_decl.jsonl"
grep -q '"target":"auth_hdr"' "$SEC_TD/aot_decl.jsonl"
./build/aks --lockdown --trace-caps="$SEC_TD/vm_decl.jsonl" run "$SEC_TD/sec_vault.aks" >/dev/null 2>&1
grep -q '"fn":"SecretDeclassify"' "$SEC_TD/vm_decl.jsonl"
grep -q '"reason":"auth_hdr"' "$SEC_TD/vm_decl.jsonl"
grep -q 'eq:true:true:false' "$SEC_TD/aot_vault.out"

cat > "$SEC_TD/ffi_inj.aks" << 'EOF'
FFILoad("bad\"\n{\"forged\":true}");
EOF
./build/aks --lockdown --trace-caps="$SEC_TD/aot_inj.jsonl" compile-aot -o "$SEC_TD/aot_inj" "$SEC_TD/ffi_inj.aks" >/dev/null 2>&1
if "$SEC_TD/aot_inj" >/dev/null 2>&1; then rm -rf "$SEC_TD"; echo "FAILED: ffi_inj allowed"; exit 1; fi
python3 - "$SEC_TD/aot_inj.jsonl" << 'PY'
import json, sys
lines = open(sys.argv[1]).read().splitlines()
assert len(lines) >= 1, "expected trace line"
for l in lines:
    obj = json.loads(l)
    assert "forged" not in obj and obj.get("decision") == "deny", obj
PY

cat > "$SEC_TD/dump_inj.aks" << 'EOF'
throw "err\"\n{\"forged\":true}";
EOF
if (cd "$SEC_TD" && "$OLDPWD/build/aks" run "$SEC_TD/dump_inj.aks" >/dev/null 2>&1); then rm -rf "$SEC_TD"; echo "FAILED: dump_inj exited 0"; exit 1; fi
python3 - "$SEC_TD/akscoredump.json" << 'PY'
import json, sys
obj = json.load(open(sys.argv[1]))
assert "forged" not in obj and "error" in obj, obj
PY
rm -rf "$SEC_TD"
./build/aks run tests/TestFuzzParser.aks
./build/aks test tests/TestFuzzParser.aks
./build/aks run tests/TestSecReAndProto.aks
./build/aks test tests/TestSecReAndProto.aks
./build/aks run tests/TestAdvancedSystemsSuite.aks
./build/aks run tests/TestRuntimeSystemsSuite.aks
./build/aks run tests/TestNextGenBreakthroughs.aks
./build/aks telescope tests/TestMirPasses.aks
./build/aks pcc-emit tests/TestMirPasses.aks -o build/test_cli.akspcc
./build/aks pcc-verify tests/TestMirPasses.aks build/test_cli.akspcc
rm -f build/test_cli.akspcc

echo "Running C Unit & Editor Protocol tests..."
./build/tests/BorrowCheckerTests
./build/tests/TypeSystemTests
./build/tests/StdlibTests
./build/tests/EcosystemTests
./build/tests/UniqueFeaturesTests
./build/tests/StaticModeTests
./build/tests/DiffOracleTests
./build/tests/FuzzTargets
./build/aks run tests/ConformanceSuite.aks
./build/tests/TestProtocols

echo "Running Industry Standard Benchmarks..."
./build/aks run tests/IndustryBenchmarks.aks

rm -f akscoredump.json jittrace* compilejit_* jitloop* *.svg tests/*.svg
rm -rf LibraryTestDir templibrarydir

echo "All POSIX tests passed successfully!"

