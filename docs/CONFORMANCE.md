# AKS Language Conformance & Verification Matrix

This matrix indexes positive and negative verification tests by specification area so every language claim maps to an executable regression check.

---

## 1. Positive Core Language Conformance (`tests/ConformanceSuite.aks`)

| ID | Feature Area | Verified Behavior |
| :--- | :--- | :--- |
| **CONF-01** | Scalars, Overflow & Booleans | Integer/float arithmetic, unary negation, `true`/`false` truthiness (`n->ival`), string concatenation, conditional `?:`. |
| **CONF-02** | Control Flow & Short-Circuit | Half-open `0..5` loops, `while`, short-circuit evaluation of `&&` and `\|\|` without evaluating RHS side effects. |
| **CONF-03** | Functions & Higher-Order Calls | Recursive calls and passing/invoking first-class `VALFN` functions (`apply_twice`). |
| **CONF-04** | Aggregates, Slices & Structs | Array indexing/slicing (`1..3`), rest destructuring, struct spread updates (`...v1`), struct methods, map lookup. |
| **CONF-05** | ADTs & Pattern Matching | Tagged enum payloads (`Ok`, `Pair`, `Empty`), match guards (`if v > 10`), and exhaustive variant arms. |
| **CONF-06** | Deterministic Lifecycles | LIFO `defer` execution order (`append 1 -> defer 2 -> defer 3`) and scoped `region (arena)` execution. |
| **CONF-07** | Structured Concurrency | `spawn`/`await`, buffered `Channel` transfers, and mutex contention (`lock`/`unlock`). |
| **CONF-08** | Contracts & Exceptions | Runtime `requires`/`ensures` contract validation and structured `try`/`catch`. |

Run via:
```sh
aks run tests/ConformanceSuite.aks
```

---

## 2. Negative (Must-Fail) Safety & Verification Conformance

| Category | Test Suite / File | Expected Diagnostic / Rejection |
| :--- | :--- | :--- |
| **Affine Moves & Borrow Checker** | [`tests/BorrowCheckerTests.c`](../tests/BorrowCheckerTests.c) (26 cases) | `E0382` use-after-move (including loops, branches & shadowing), `E0499` double mutable borrow, `E0502` mutable + immutable conflict, `E0515` return of local ref, `E0596` mutate via `&T`. |
| **Type System & Exhaustiveness** | [`tests/TypeSystemTests.c`](../tests/TypeSystemTests.c) (7 cases) | Type mismatch (`int` vs `bool`), non-exhaustive `match` missing variant rejection, dependent array shape checking. |
| **Runtime Memory & Race Sanitizers** | `tests/TestFailSanitizerOob.aks`, `TestFailSanitizerUaf.aks`, `TestFailSanitizerRace.aks` | ASan OOB, ASan UAF quarantine trap, TSan unsynchronized race abort. |
| **Capabilities & Strict Overflow** | `tests/TestSecurity.aks`, `tests/testOverflow.aks`, `tests/TestStrictFail*.aks` | Denied `GetEnv`/`ENV` capability trap, `--strict-overflow` trap, strict typing failures. |
| **Verifier / Frontier Rejections** | [`tests/StaticModeTests.c`](../tests/StaticModeTests.c) (103 cases) | Nondeterminism in `@zkprove`, un-noised raw leak in `@dp`, scope escape in `@ephemeral`, heap alloc/recursion in `@realtime`, invalid choreography Knowledge-of-Choice. |

---

## 3. Differential Execution & Fuzzing

- **Cross-Backend Differential Oracle:** [`tests/DiffOracleTests.c`](../tests/DiffOracleTests.c) + [`tests/TestDifferentialSuite.aks`](../tests/TestDifferentialSuite.aks) compare Stack VM (`disable_reg_vm=1`), Register VM, x86-64/ARM64 JIT (`jitmode=1`), precompiled `.aksb` (`CompWrt` + `VMLoad`), and C99 AOT (`CompAot` / `compile-exe`) across deterministic numeric and recursive workloads.
- **Compiler & Bytecode Deserializer Fuzzing:** [`tests/FuzzTargets.c`](../tests/FuzzTargets.c) runs both malformed source inputs through `Parse`/`CompCompile`/`MIRLowerProgram`/`MIRVerify` and malformed `.aksb` payloads through `VMLoad`, supporting both standalone CI runs and `-DAKS_LIBFUZZER` coverage fuzzing under ASan + UBSan.
