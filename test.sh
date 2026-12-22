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

./build/aks --lockdown --allow-net=api.example.com:443 run examples/SecretFlowDemo.aks | grep '8. Vault slot destroyed' >/dev/null
./build/aks run examples/SecretFlowDemo.aks | grep '8. Vault slot destroyed' >/dev/null

cat > "$SEC_TD/af_deny.aks" << 'EOF'
@secret let tok = "tok_deny_1";
let h = SecretBind(tok);
let r = SecretAuthFetch("GET", "https://api.example.com/me", h, "X-AKS-Token", "api.example.com");
assert(!r.ok && Length(r.error) > 0, "expected NET denial");
println("deny:" + r.error);
SecretDestroy(h);
EOF
./build/aks --lockdown --trace-caps="$SEC_TD/aot_af_deny.jsonl" compile-aot -o "$SEC_TD/aot_af_deny" "$SEC_TD/af_deny.aks" >/dev/null 2>&1
AKS_CAP_TRACE="$SEC_TD/aot_af_deny.jsonl" "$SEC_TD/aot_af_deny" | grep 'NET permission denied' >/dev/null
grep -q '"fn":"SecretAuthFetch"' "$SEC_TD/aot_af_deny.jsonl"
grep -q '"decision":"deny"' "$SEC_TD/aot_af_deny.jsonl"

cat > "$SEC_TD/af_checks.aks" << 'EOF'
@secret let tok = "tok_check_2";
let h = SecretBind(tok);
let rt_http = "http://api.example.com/me";
let r1 = SecretAuthFetch("GET", rt_http, h, "X-AKS-Token", "api.example.com");
assert(!r1.ok, "http must fail");
let r2 = SecretAuthFetch("GET", "https://api.example.com@evil.test/steal", h, "X-AKS-Token", "api.example.com");
assert(!r2.ok, "userinfo must fail");
let r3 = SecretAuthFetch("GET", "https://api.example.com/me", h, "X-A\r\nX-B", "api.example.com");
assert(!r3.ok, "crlf header must fail");
let raw_tok = "not_a_handle";
let r4 = SecretAuthFetch("GET", "https://api.example.com/me", raw_tok, "X-AKS-Token", "api.example.com");
assert(!r4.ok, "raw string handle must fail");
let r5 = SecretAuthFetch("GET", "https://other.example.com/me", h, "X-AKS-Token", "api.example.com");
assert(!r5.ok, "host mismatch must fail");
let r6 = SecretAuthFetch("GET", "https://api.example.com:443abc/me", h, "X-AKS-Token", "api.example.com");
assert(!r6.ok, "junk port must fail");
let r7 = SecretAuthFetch("GET", "https://user:pass@api.example.com/me", h, "X-AKS-Token", "api.example.com");
assert(!r7.ok, "user:pass must fail");
let r8 = SecretAuthFetch("GET", "https://api.example.com./me", h, "X-AKS-Token", "api.example.com");
assert(!r8.ok, "trailing dot must fail");
let r9 = SecretAuthFetch("GET", "https://api.example.com%2eevil.test/me", h, "X-AKS-Token", "api.example.com");
assert(!r9.ok, "percent-encoded host must fail");
assert(SecretDestroy(h), "destroy ok");
let r10 = SecretAuthFetch("GET", "https://api.example.com/me", h, "X-AKS-Token", "api.example.com");
assert(!r10.ok, "destroyed handle must fail");
let h2 = SecretBind(tok);
let r11 = SecretAuthFetch("GET", "https://other.example.com/me", h2, "X-AKS-Token", "other.example.com");
assert(!r11.ok && r11.error != "", "out-of-scope host must fail");
let r12 = SecretAuthFetch("GET", "https://api.example.com:8443/me", h2, "X-AKS-Token", "api.example.com");
assert(!r12.ok && r12.error != "", "out-of-scope port must fail");
let r13 = SecretAuthFetch("GET", "https://api.example.com/ok\r\nX-Evil: 1", h2, "X-AKS-Token", "api.example.com");
assert(!r13.ok && r13.error != "", "path CRLF must fail");
let r14 = SecretAuthFetch("GET", "https://api.example.com/ok bad", h2, "X-AKS-Token", "api.example.com");
assert(!r14.ok && r14.error != "", "path space must fail");
let r15 = SecretAuthFetch("GET", "https://api.example.com/me", h2, "Host", "api.example.com");
assert(!r15.ok && r15.error != "", "Host header override must fail");
let r16 = SecretAuthFetch("GET", "https://api.example.com:+443/me", h2, "X-AKS-Token", "api.example.com");
assert(!r16.ok && r16.error != "", "+443 port must fail");
SecretDestroy(h2);
println("af_checks:ok");
EOF
./build/aks --lockdown --allow-net=api.example.com:443 compile-aot -o "$SEC_TD/aot_af_checks" "$SEC_TD/af_checks.aks" >/dev/null 2>&1
AKS_TRACE_CAPS="$SEC_TD/aot_af_scope.jsonl" "$SEC_TD/aot_af_checks" | grep 'af_checks:ok' >/dev/null
grep -q '"decision":"deny"' "$SEC_TD/aot_af_scope.jsonl"

cat > "$SEC_TD/af_cidr.aks" << 'EOF'
@secret let tok = "tok_cidr";
let h = SecretBind(tok);
let r = SecretAuthFetch("GET", "https://1.2.3.4.attacker.example/me", h, "X-AKS-Token", "1.2.3.4.attacker.example");
assert(!r.ok && r.error != "", "CIDR prefix spoofing must fail");
SecretDestroy(h);
println("af_cidr:ok");
EOF
./build/aks --lockdown --allow-net=1.2.3.0/24 compile-aot -o "$SEC_TD/aot_af_cidr" "$SEC_TD/af_cidr.aks" >/dev/null 2>&1
"$SEC_TD/aot_af_cidr" | grep 'af_cidr:ok' >/dev/null

if command -v openssl >/dev/null 2>&1 && command -v python3 >/dev/null 2>&1; then
  openssl req -x509 -newkey rsa:2048 -nodes -keyout "$SEC_TD/k.pem" -out "$SEC_TD/c.pem" -days 1 \
    -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" >/dev/null 2>&1
  python3 - "$SEC_TD/c.pem" "$SEC_TD/k.pem" "$SEC_TD/port.txt" "$SEC_TD/steal.hits" << 'PY' &
import http.server, socketserver, ssl, sys
cert, key, pfile, sfile = sys.argv[1], sys.argv[2], sys.argv[3], sys.argv[4]
class H(http.server.BaseHTTPRequestHandler):
    def do_GET(self):
        if self.path == "/redir":
            self.send_response(302)
            self.send_header("Location", f"https://localhost:{self.server.server_address[1]}/steal")
            self.send_header("Content-Length", "0")
            self.send_header("Connection", "close")
            self.end_headers()
            return
        if self.path == "/chunked":
            payload = b"6\r\ntls_ch\r\n3\r\nunk\r\n0\r\n\r\n"
            self.send_response(200)
            self.send_header("Transfer-Encoding", "chunked")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(payload)
            return
        if self.path == "/steal":
            with open(sfile, "a") as sf:
                sf.write("hit\n")
            self.send_response(200)
            self.send_header("Content-Length", "5")
            self.send_header("Connection", "close")
            self.end_headers()
            self.wfile.write(b"stale")
            return
        tok = self.headers.get("X-AKS-Token", "")
        ok = (tok == "loop_tok_99")
        body = b"tls_ok" if ok else b"bad_tok"
        self.send_response(200 if ok else 403)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Connection", "close")
        self.end_headers()
        self.wfile.write(body)
    def log_message(self, *args):
        pass
class S(socketserver.TCPServer):
    allow_reuse_address = True
srv = S(("127.0.0.1", 0), H)
ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
ctx.load_cert_chain(certfile=cert, keyfile=key)
srv.socket = ctx.wrap_socket(srv.socket, server_side=True)
with open(pfile, "w") as f:
    f.write(str(srv.server_address[1]))
srv.serve_forever()
PY
  SRV_PID=$!
  PORT=""
  for _ in $(seq 1 50); do
    if [ -s "$SEC_TD/port.txt" ]; then PORT=$(cat "$SEC_TD/port.txt"); break; fi
    sleep 0.1
  done
  if [ -z "$PORT" ]; then
    kill "$SRV_PID" 2>/dev/null || true; wait "$SRV_PID" 2>/dev/null || true
    rm -rf "$SEC_TD"; echo "FAILED: TLS loopback server did not start"; exit 1
  fi
  cat > "$SEC_TD/tls_loop.aks" << EOF
@secret let tok = "loop_tok_99";
let h = SecretBind(tok);
let r = SecretAuthFetch("GET", "https://localhost:$PORT/check", h, "X-AKS-Token", "localhost");
println(str(r.status) + ":" + str(r.ok) + ":" + r.body + ":" + r.error);
SecretDestroy(h);
EOF
  cat > "$SEC_TD/tls_redir.aks" << EOF
@secret let tok = "loop_tok_99";
let h = SecretBind(tok);
let r = SecretAuthFetch("GET", "https://localhost:$PORT/redir", h, "X-AKS-Token", "localhost");
println(str(r.status) + ":" + str(r.ok) + ":" + r.error);
SecretDestroy(h);
EOF
  cat > "$SEC_TD/tls_chunk.aks" << EOF
@secret let tok = "loop_tok_99";
let h = SecretBind(tok);
let r = SecretAuthFetch("GET", "https://localhost:$PORT/chunked", h, "X-AKS-Token", "localhost");
println(str(r.status) + ":" + str(r.ok) + ":" + r.body + ":" + r.error);
SecretDestroy(h);
EOF
  VM_UNTRUSTED=$(./build/aks --lockdown --allow-net="localhost:$PORT" run "$SEC_TD/tls_loop.aks" | grep -v '^Memory diagnostics:' || true)
  VM_TRUSTED=$(SSL_CERT_FILE="$SEC_TD/c.pem" ./build/aks --lockdown --allow-net="localhost:$PORT" run "$SEC_TD/tls_loop.aks" | grep -v '^Memory diagnostics:' || true)
  VM_REDIR=$(SSL_CERT_FILE="$SEC_TD/c.pem" ./build/aks --lockdown --allow-net="localhost:$PORT" run "$SEC_TD/tls_redir.aks" | grep -v '^Memory diagnostics:' || true)
  VM_CHUNK=$(SSL_CERT_FILE="$SEC_TD/c.pem" ./build/aks --lockdown --allow-net="localhost:$PORT" run "$SEC_TD/tls_chunk.aks" | grep -v '^Memory diagnostics:' || true)
  ./build/aks --lockdown --allow-net="localhost:$PORT" compile-aot -o "$SEC_TD/aot_tls" "$SEC_TD/tls_loop.aks" >/dev/null 2>&1
  ./build/aks --lockdown --allow-net="localhost:$PORT" compile-aot -o "$SEC_TD/aot_redir" "$SEC_TD/tls_redir.aks" >/dev/null 2>&1
  ./build/aks --lockdown --allow-net="localhost:$PORT" compile-aot -o "$SEC_TD/aot_chunk" "$SEC_TD/tls_chunk.aks" >/dev/null 2>&1
  AOT_UNTRUSTED=$("$SEC_TD/aot_tls" | grep -v '^Memory diagnostics:' || true)
  AOT_TRUSTED=$(SSL_CERT_FILE="$SEC_TD/c.pem" "$SEC_TD/aot_tls" | grep -v '^Memory diagnostics:' || true)
  AOT_REDIR=$(SSL_CERT_FILE="$SEC_TD/c.pem" "$SEC_TD/aot_redir" | grep -v '^Memory diagnostics:' || true)
  AOT_CHUNK=$(SSL_CERT_FILE="$SEC_TD/c.pem" "$SEC_TD/aot_chunk" | grep -v '^Memory diagnostics:' || true)
  kill "$SRV_PID" 2>/dev/null || true; wait "$SRV_PID" 2>/dev/null || true
  case "$VM_UNTRUSTED" in 0:false:*) ;; *) rm -rf "$SEC_TD"; echo "FAILED: VM accepted untrusted cert: $VM_UNTRUSTED"; exit 1 ;; esac
  if [ "$VM_TRUSTED" != "200:true:tls_ok:" ]; then rm -rf "$SEC_TD"; echo "FAILED: VM TLS loopback got: $VM_TRUSTED"; exit 1; fi
  if [ "$VM_REDIR" != "302:false:" ]; then rm -rf "$SEC_TD"; echo "FAILED: VM redirect got: $VM_REDIR"; exit 1; fi
  if [ "$VM_CHUNK" != "200:true:tls_chunk:" ]; then rm -rf "$SEC_TD"; echo "FAILED: VM chunked got: $VM_CHUNK"; exit 1; fi
  case "$AOT_UNTRUSTED" in 0:false:*) ;; *) rm -rf "$SEC_TD"; echo "FAILED: AOT accepted untrusted cert: $AOT_UNTRUSTED"; exit 1 ;; esac
  if [ "$AOT_TRUSTED" != "200:true:tls_ok:" ]; then rm -rf "$SEC_TD"; echo "FAILED: AOT TLS loopback got: $AOT_TRUSTED"; exit 1; fi
  if [ "$AOT_REDIR" != "302:false:" ]; then rm -rf "$SEC_TD"; echo "FAILED: AOT redirect got: $AOT_REDIR"; exit 1; fi
  if [ "$AOT_CHUNK" != "200:true:tls_chunk:" ]; then rm -rf "$SEC_TD"; echo "FAILED: AOT chunked got: $AOT_CHUNK"; exit 1; fi
  if [ -e "$SEC_TD/steal.hits" ]; then rm -rf "$SEC_TD"; echo "FAILED: redirect target /steal was contacted"; exit 1; fi
fi

rm -rf "$SEC_TD"
./build/aks run tests/TestFuzzParser.aks
./build/aks test tests/TestFuzzParser.aks
./build/aks run tests/TestSecReAndProto.aks
./build/aks test tests/TestSecReAndProto.aks
./build/aks run tests/TestAdvancedSystemsSuite.aks
./build/aks run tests/TestRuntimeSystemsSuite.aks
./build/aks run tests/TestVerificationSuite.aks
./build/aks run tests/TestTimeTravel.aks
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

