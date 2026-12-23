# The AKS Programming Language

[![AKS Matrix CI/CD](https://github.com/aks-lang/aks-lang/actions/workflows/ci.yml/badge.svg)](https://github.com/aks-lang/aks-lang/actions/workflows/ci.yml)
[![AKS CI](https://github.com/aks-lang/aks-lang/actions/workflows/aks-ci.yml/badge.svg)](https://github.com/aks-lang/aks-lang/actions/workflows/aks-ci.yml)
[![Version](https://img.shields.io/badge/version-v1.3.1-informational.svg)](VERSION)
[![Platform](https://img.shields.io/badge/platform-Windows%20x64%20%7C%20Linux%20x64%20%7C%20macOS%20ARM64-blue.svg)](#quick-start)
[![Engine](https://img.shields.io/badge/engine-VM%20%2B%20SSA%20JIT%20%2B%20aksmir%20AOT-purple.svg)](ARCHITECTURE.md)
[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)

**Your secrets should stay secret.** A systems and application programming language with compiler-enforced information-flow security (**AKS SecretFlow**) and runtime secret protection across the VM, JIT, AOT, and LSP.

### Core Focus: AKS SecretFlow
- **Static information-flow enforcement (`SEC001`):** `@secret` declarations and `SecretBind` values are tracked across aliases, branches, loops, closures, containers, destructuring, indirect calls, sink aliases, callback parameters, recursive returns, and FFI/raw sinks (`FFILoad`, `FFISym`, `FFICall`, `FFIFree`, `RawSyscall`, `InlineAsm`).
- **Explicit, audited declassification:** Unsanitized leaks fail compilation (`SEC001`). Unkeyed `SecretHash()` **remains tainted** because BLAKE2b-256 does not protect low-entropy secrets from dictionary guessing; disclosing a fingerprint requires explicit `SecretDeclassify(SecretHash(val), "reason")`. `aksls` provides real `WorkspaceEdit` quick-fixes that wrap flagged identifiers in `SecretDeclassify(<var>, "REVIEW_REASON")` (never auto-inserting `SecretHash()`). When a secret legitimately crosses a boundary, `SecretDeclassify(val, "reason")` requires a non-empty, non-whitespace string-literal reason and records a JSON-escaped audit event when `--trace-caps` / `AKS_CAP_TRACE` is enabled.
- **Runtime classification & buffer wiping:** `AKSString.is_secret` propagates through string/JSON transforms (`+`, `Substring`, `split`, `replace`, `trim`, `trim_start`, `trim_end`, `lines`, `chars`, `repeat`, `Utf8CharAt`, `lower`, `upper`, `RegexSearch`, `RegexReplace`, `UnicodeNormalize`, `JSONStringifyC`, `JsonStringify`), redacts accidental prints/coredumps as `[REDACTED]`, backs `SecretBind`/`SecretVerifyEqual`/`SecretHash` (BLAKE2b-256 fingerprint — **not** for password hashing; use Argon2id/scrypt/PBKDF2) with a blinded XOR-pad vault, and wipes owned/grown temp buffers with `AksCryptoSecureZero()`.
- **Host-scoped TLS auth:** `SecretAuthFetch(method, url, vault_handle, header_name, allowed_host [, body])` sends a `SecretBind()` handle over verified TLS (`https://`, strict hostname/port parsing rejecting `@` userinfo and trailing dots, exact host match, disabled redirects, `WINHTTP_ACCESS_TYPE_NO_PROXY` on Windows, dual-stack `addrinfo` fallback with POSIX private/loopback/link-local DNS resolution blocking for non-literal/non-`localhost` hosts, and baked per-host `--allow-net` enforcement in both VM and AOT) and zeroes header buffers right after send across both VM and AOT.
- **Honest boundaries:** `SecretHash()` is not a password KDF and remains tainted until explicitly declassified (use `hmac_sha256` with a separately protected key for keyed pseudonymization, or Argon2id/scrypt/PBKDF2 for low-entropy passwords); `SecretDestroy()` zeroes only the vault slot (not original literal/stack/register copies); Windows WinHTTP does not expose resolved IPs pre-send. Native C libraries behind FFI, hardware/timing side channels, OS swap/pagefiles, and independent third-party cryptographic audits are **not** guaranteed. See [`docs/SecretFlow.md`](docs/SecretFlow.md), [`docs/SecretFlowPaper.md`](docs/SecretFlowPaper.md), [`docs/SecretFlowReview.md`](docs/SecretFlowReview.md), [`examples/SecretFlowDemo.aks`](examples/SecretFlowDemo.aks), and [`docs/ThreatModel.md`](docs/ThreatModel.md).

```aks
@secret let api_key = "sk-example";
// println(api_key); // blocked at compile time with SEC001
// println(SecretHash(api_key)); // also blocked: unkeyed hash stays tainted
let fingerprint = SecretDeclassify(SecretHash(api_key), "fingerprint_audit");
println(fingerprint); // allowed: explicitly audited 64-char BLAKE2b-256 fingerprint
let scoped = SecretDeclassify(api_key, "header_len_check"); // audited via --trace-caps
println(Length("Bearer " + scoped)); // narrowly scoped use without printing plaintext
```

### Supporting Architecture
1. **Execution & Compilation:** Dual-tier bytecode VM (stack + register) with x86-64/ARM64 JIT and `aksmir` SSA compilation to C99, LLVM IR, freestanding NoStd C, WebAssembly/WASI, MLIR, and SPIR-V.
2. **Explicit Ownership & Hybrid Memory Management:** Compile-time affine borrow checking (`E0382`/`E0499`/`E0502`), explicit arena regions (`region (r)`), scoped `defer`/`errdefer`, thread-safe atomic RC with static RC elision, and cycle collection.
3. **Unified Single-Binary Toolchain:** Compiler, formatter (`aks fmt`), linter (`aks lint`), package manager (`aks pkg`), LSP (`aksls`), DAP, C-header binder (`aks bind`), fuzzing, SBOM export, and multi-target builders without external runtime dependencies.

See [`docs/CONFORMANCE.md`](docs/CONFORMANCE.md) for the conformance & differential verification suite, [`docs/ThreatModel.md`](docs/ThreatModel.md) for explicit trust boundaries and module maturity labels (`Stable` / `Beta` / `Experimental`), [`docs/CryptoSecurityAnalysis.md`](docs/CryptoSecurityAnalysis.md) for ZK complexity & FHE parameter-security analysis, and [`benchmarks/README.md`](benchmarks/README.md) for transparent multi-language benchmark reproduction.

### Subsystem Maturity Overview

| Tier | Subsystems | Verification Status |
| :--- | :--- | :--- |
| **Stable** | Lexer, parser, typechecker, borrow/ownership checker, stack & register VM, ARC + cycle GC, core stdlib, LSP/DAP, `aksfmt`, `akslint`, `pkg` | Conformance suite, `BorrowCheckerTests` (28), `TypeSystemTests` (20), `StdlibTests` (10), `FuzzTargets`, ASan+UBSan+LSan |
| **Beta** | **AKS SecretFlow** (static `SEC001` taint verifier, runtime `is_secret`/zeroization, blinded vault & `SecretAuthFetch`), two-tier SSA JIT (x86-64 / ARM64), C99 AOT, LLVM IR, NoStd C, WASM/WASI, MLIR, Vulkan/SPIR-V offload, autodiff, custom crypto/TLS, sandbox & ROE binary tooling | `TestCoreSecurity.aks`, `TestSecretFlowAdversarial.aks` (54 cases), `TestSecretFlowParity.aks`, differential oracle (`DiffOracleTests`, 12/12), `StaticModeTests` (113/113), `EcosystemTests` (22/22), `FuzzTargets` (182/57/81), Node WASM / Vulkan `llvmpipe` CI; SecretFlow not yet independently audited (see [`docs/SecretFlowPaper.md`](docs/SecretFlowPaper.md)) |
| **Experimental** | Constant-time MIR hardening (`mir_pcc_ct.c`), ZK-VM prover (`@zkprove`), Ring-LWE BFV FHE, differential privacy (`@dp`), `@ephemeral`, `@realtime` WCET, CEGIS, session choreographies, distributed worker teleportation | Prototype test coverage only; cryptographic, timing, & formal claims are **not** independently audited (see [`docs/ThreatModel.md`](docs/ThreatModel.md)) |

---

## Table of Contents

- [Architectural Highlights](#architectural-highlights)
- [Interactive Learning & Onboarding Suite](#interactive-learning--onboarding-suite)
  - [1. Interactive Guided Tour (`aks tour`)](#1-interactive-guided-tour-aks-tour)
  - [2. Hands-On Interactive Tutorials (`aks tutorial`)](#2-hands-on-interactive-tutorials-aks-tutorial)
  - [3. Local Web Playground (`aks playground`)](#3-local-web-playground-aks-playground)
  - [4. Interactive Computational Notebook (`aks notebook`)](#4-interactive-computational-notebook-aks-notebook)
  - [5. Curated Production Examples Catalog (`aks examples`)](#5-curated-production-examples-catalog-aks-examples)
  - [6. Built-in Technical Reference System (`aks help`)](#6-built-in-technical-reference-system-aks-help)
  - [7. Error Explanation & Diagnostic Engine (`aks explain`)](#7-error-explanation--diagnostic-engine-aks-explain)
  - [8. Developer Quick-Reference Cheatsheet (`aks cheatsheet`)](#8-developer-quick-reference-cheatsheet-aks-cheatsheet)
  - [9. Automated Code Migration Assistant (`aks migrate`)](#9-automated-code-migration-assistant-aks-migrate)
  - [10. API Documentation Generator (`aks doc`)](#10-api-documentation-generator-aks-doc)
  - [11. Terminal & HTML Syntax Highlighter (`aks highlight`)](#11-terminal--html-syntax-highlighter-aks-highlight)
- [Modern Language Showcase](#modern-language-showcase)
- [Quick Start](#quick-start)
- [Repository Layout & Documentation](#repository-layout--documentation)
- [Developer Tooling & CLI Reference](#developer-tooling--cli-reference)
- [The AKS Textbook & Documentation](#the-aks-textbook--documentation)
- [Contributing, Security & Changelog](#contributing-security--changelog)
- [Copyright & License](#copyright--license)

---

## Architectural Highlights

- **Multi-Tier Execution & Compilation Pipeline**:
  - Hybrid stack/register bytecode Virtual Machine with inline caching, live task teleportation checkpoints (`AKSTEL01`), Deterministic Simulation Testing (`AksDstContext`), Reversible Time-Travel & Counterfactual Forking (`aks timetravel --fork`), Zero-Downtime State-Lens Hot Code Upgrades (`HotUpgradeSimulate`), and async `io_uring`/IOCP I/O integration.
  - Built-in ZK-VM Execution Prover (`@zkprove`, `ZkProveCall`, `aks prove`) emitting Goldilocks $\mathbb{F}_p$ AIR traces, Blake2b Merkle commitments, and Fiat-Shamir proofs ($O(Q \log N_{\text{padded}})$ query verification, `AKSZK01` — experimental, pending independent review; see [Crypto & Security Analysis](docs/CryptoSecurityAnalysis.md)).
  - Two-tier native JIT (`--jit`) combining hot-loop trace compilation with CFG Cytron SSA method compilation (`JitOptimizeMethodSSA`, linear-scan register allocation) on x86-64 and ARM64.
  - Mid-level SSA IR (`aksmir`) with `mem2reg`, dominators, LICM, GVN, superblock E-Graph equality saturation, affine difference-bound proof elision, closed-form polynomial/XOR loop telescoping, reverse-mode autodiff, Vulkan SPIR-V GPU offload, LLVM IR (`compile-llvm`), standalone C99 (`compile-exe`, `compile-aot`), freestanding kernels (`compile-nostd`), WebAssembly/WASI (`wasm`), and MLIR dialects.
- **Hybrid Deterministic & Cycle-Safe Memory Model**:
  - Affine borrow checker with non-lexical lifetimes, zero-overhead move semantics, and static linear asset conservation checking (`AssetConservationVerify`).
  - Explicit region scopes (`region (r) { ... }`) with bump arena allocation and `O(1)` reset (`r.Reset()`).
  - Guaranteed scope-exit cleanup via `defer`, transactional error unwinding via `errdefer`, and deterministic `Drop` lifecycle hooks.
  - Atomic reference counting paired with an incremental Bacon-Rajan suspect-root cycle collector and built-in ASan/TSan instrumentation (`--sanitize=address,thread`).
- **Dual-Mode Static Typing, Synthesis & Formal Verification**:
  - Seamless transition from rapid dynamic scripting to strict static verification (`--strict-types`), Hindley-Milner inference, AST refinement predicates (`{...}`), incremental signature caching (`--incremental`), ADTs, dependent array shapes, and contracts (`requires` / `ensures`).
  - Static `@realtime` WCET & zero-allocation verification (`@realtime(budget)` / `WcetVerifyFn`), offline CEGIS program synthesis (`SynthCegisFn`), counterfactual causal MIR hot-patch repair (`CausalDiagnosePatch`), multiparty session-typed choreographies (`choreo` / `aks choreo-check`) with compile-time Knowledge-of-Choice + deadlock proofs, DBSP $\mathbb{Z}$-set $O(|\Delta|)$ incremental joins (`DbspJoin*`), and Ed25519-signed Proof-Carrying Code (`AKSPCC01`).
- **Cryptographic Compute, Security & Taint Isolation**:
  - Information-flow `secret` taint verifier blocking print/net/FS/branch leaks alongside CSPRNG XOR-reblinded encrypted RAM (`SecretVerifyProgram`, `SecretBind`), compile-time $(\varepsilon, \delta)$-differential privacy (`@dp` + Blake2b privacy budget ledger `DpBudgetNew`/`DpRelease`), cryptographic Right-to-Be-Forgotten ephemeral epochs (`@ephemeral`, XOR+MAC RAM, $O(1)$ root-key shred + Ed25519 `AKSEPH01` erasure receipts), constant-time branchless MIR hardening (`aks ct-verify --harden`), Zero-Trust capability leases (`CapMintLease`), burn-after-$N$ policy capsules (`AKSPOL01`), and verifiable media redaction (`AKSPRV01`).
  - Native negacyclic Ring-LWE BFV prototype (`FheKeygen`..`FheMul`; $N=1024, q \approx 53$-bit experimental parameters — see [Crypto & Security Analysis](docs/CryptoSecurityAnalysis.md)) and post-quantum RLWE-256 + Ed25519 origin-bound auth (`ZkPqRegister`..`ZkPqVerifyProof`).
- **Hardware Acceleration, CRDT Fabric & Distributed Mesh**:
  - 256-bit AVX/AVX2 vector acceleration, native unboxed vector primitives (`Vec2`, `Vec3`, `Vec4`), component swizzling (`.xyzw`), and borrow-proven multi-thread AutoPar reductions.
  - Shared-nothing Actor model (`actor`, `Spawn`, `Send`, `Call`), structured concurrency (`nursery`), green fibers, channels/select, lock-free primitives, conflict-free replicated data types (`CrdtNew`/`CrdtMerge`), UDP/TCP compute worker mesh (`aks worker`, `AKSW01`), and mid-function task teleportation (`TeleportRunAndMigrate`).

> See [`ARCHITECTURE.md`](ARCHITECTURE.md) for the full compiler, MIR, JIT, and runtime module breakdown.

---

## Interactive Learning & Onboarding Suite

AKS provides the most comprehensive, developer-first onboarding and learning ecosystem of any modern systems language. All learning tools are built directly into the single `aks.exe` binary with **zero external dependencies**.

```
                        AKS Developer Onboarding Suite
 ┌───────────────────────────────┬───────────────────────────────┐
 │          Interactive          │      Assisted Discovery       │
 ├───────────────────────────────┼───────────────────────────────┤
 │  aks tour        Guided Walk  │  aks help        32 Manuals   │
 │  aks tutorial    12 Lessons   │  aks examples    28 Templates │
 │  aks playground  Browser Web  │  aks explain     Fix Advisor  │
 │  aks notebook    Web Notebook │  aks cheatsheet  Quick Ref    │
 ├───────────────────────────────┴───────────────────────────────┤
 │                      Developer Productivity                   │
 ├───────────────────────────────┬───────────────────────────────┤
 │  aks migrate     Code Porter  │  aks highlight   HTML/ANSI    │
 │  aks doc         HTML/MD Docs │  aks fmt / lint  Auto-Styling │
 └───────────────────────────────┴───────────────────────────────┘
```

---

### 1. Interactive Guided Tour (`aks tour`)

Take a hands-on, progressive walkthrough of the fundamental concepts, idioms, and paradigms of AKS directly in your terminal:

```cmd
aks tour
```

You can jump to specific topics at any time:
```cmd
aks tour 1    # Variables, Constants, and Dynamic Types
aks tour 2    # Functions, Default Arguments, and Closures
aks tour 3    # Affine Ownership, Borrowing, and Memory Safety
aks tour 4    # Concurrency, Channels, and Lightweight Tasks
aks tour 5    # Advanced Features: Lazy Iterators and SIMD
```

---

### 2. Hands-On Interactive Tutorials (`aks tutorial`)

Practice real coding challenges with an automated in-terminal grading engine across **12 progressive lessons**:

```cmd
# Display current tutorial status and progress
aks tutorial

# Generate exercise template at 'tutorialexercise.aks' for the current lesson
aks tutorial start

# Run automated tests on your solution
aks tutorial verify

# Reset tutorial progress back to Lesson 1
aks tutorial reset
```

#### Curriculum:
1. **Variables, Constants & Types**: Variable binding, immutable constants, and type casting.
2. **Collections: Arrays & Hash Maps**: Array indexing, slice manipulation, and associative maps.
3. **Functions & Higher-Order Callbacks**: First-class functions, parameter passing, and callback closures.
4. **Structs, Constructors & Method Blocks**: User-defined structs, constructors, and `impl` method blocks.
5. **Pattern Matching & Guards**: Native `match` expressions, variant branching, and pattern guards.
6. **Concurrency & Typed Channels**: Asynchronous tasks with `spawn`/`await` and buffered communication channels.
7. **Mathematics & Numerics**: High-precision square roots, trigonometric functions, and powers.
8. **Cryptography & Secure Digests**: Industry-standard cryptographic primitives and SHA-256 digests.
9. **Option & Result Ergonomics**: First-class algebraic variants (`Some`, `Ok`, `Err`), variant checks, and unwrapping.
10. **Lazy Iterator Pipelines**: Composable lazy data streams, mapping, filtering, and reduction.
11. **Scope Cleanup with Defer**: Deterministic block-exit resource cleanup with `defer`.
12. **Region Scopes & Arena Allocation**: Bump-pointer allocation, memory introspection, and zero-leak resets.

---

### 3. Local Web Playground (`aks playground`)

Launch a local, browser-based execution environment powered by an embedded HTTP server:

```cmd
aks playground
# Starting AKS Interactive Web Playground at http://localhost:8000
```

- **Interactive Code Editor**: Write and test AKS scripts with instant feedback.
- **Real-Time Execution**: Direct socket connection to the local VM for sub-millisecond execution.
- **Pre-Loaded Examples**: Browse and load standard library snippets in one click.
- **Zero Config**: Requires no Node.js, Python, or external web dependencies.

Specify a custom port:
```cmd
aks playground 8080
```

---

### 4. Interactive Computational Notebook (`aks notebook`)

Run computational code cells sequentially in an interactive web notebook interface:

```cmd
aks notebook 8888
# Starting AKS Interactive Notebook on http://localhost:8888
```

- Run isolated code blocks, inspect intermediate values, and visualize data structures.
- Perfect for scientific computing, algorithmic exploration, and rapid prototyping.

---

### 5. Curated Production Examples Catalog (`aks examples`)

Access 28 fully implemented, production-grade example scripts spanning every domain of the language:

```cmd
# List all 28 curated example templates
aks examples list

# View the full source code of an example
aks examples show http
aks examples show actors
aks examples show simd
aks examples show autodiff

# Copy an example directly into your project
aks examples copy http server.aks
aks examples copy collections app_collections.aks
```

#### Available Categories:
- **Core Language**: `syntax`, `types`, `contracts`, `effects`, `options`, `defer`, `arena`, `unsafe`
- **Data & Collections**: `collections`, `weakref`, `iterators`, `modules`
- **Concurrency & Parallelism**: `concurrency`, `actors`, `lockfree`, `parallel`, `jit`
- **Numerics & Systems**: `math`, `autodiff`, `units`, `simd`, `crypto`, `networking`, `os`, `ffi`

---

### 6. Built-in Technical Reference System (`aks help`)

Browse comprehensive technical reference manuals directly from the command line:

```cmd
# Display topic index
aks help

# Read detailed topic documentation
aks help syntax        # Lexical grammar, let/const, control flow, functions
aks help types         # Static mode, HM inference, ADTs, dependent arrays
aks help concurrency   # Fibers, spawn/await, channels, mutexes
aks help lockfree      # Treiber stack, MPSC queues, hazard pointers
aks help iterators     # Lazy iterator pipelines and consumers
aks help options       # Option/Result ergonomics, unwrapping, ? operator
aks help memory        # Region scopes, bump arenas, and lifecycle hooks
aks help collections   # Set, Deque, PriorityQueue, LRUCache, BitSet
aks help file          # File streaming, line-by-line reading, atomic ops
aks help logger        # Multi-level structured logging (JSON and text)
aks help http          # Async HTTP server and client
aks help datetime      # ISO formatting, UTC timestamps, and DateTime
```

---

### 7. Error Explanation & Diagnostic Engine (`aks explain`)

Understand cryptic bugs and compiler errors instantly with root-cause analysis and suggested fixes:

```cmd
# Explain by compiler error code or message
aks explain E0382
aks explain "use of moved value"
aks explain "cannot assign to const variable"
aks explain "type mismatch"
```

The engine provides:
- **Plain English Explanation**: Why the compiler rejected the code.
- **Root Cause Diagram**: ASCII visualization of the invalid state (e.g., move semantics).
- **Corrected Code Pattern**: Idiomatic fix showing how to borrow, clone, or restructure.

---

### 8. Developer Quick-Reference Cheatsheet (`aks cheatsheet`)

Display or export a complete syntax and standard library cheat sheet:

```cmd
# Print cheatsheet to terminal
aks cheatsheet

# Export formatted Markdown cheatsheet
aks cheatsheet cheatsheet.md
```

---

### 9. Automated Code Migration Assistant (`aks migrate`)

Transition existing codebases from other languages to idiomatic AKS syntax:

```cmd
aks migrate legacy_script.py
aks migrate algorithm.js
aks migrate service.rs
```

- Analyzes foreign constructs and maps them to AKS primitives (`let`, `const`, `fn`, `match`, `?`).
- Translates common standard library methods (e.g., array operations, map methods, string manipulation).
- Generates inline migration notes explaining key architectural differences.

---

### 10. API Documentation Generator (`aks doc`)

Generate high-quality documentation from doc comments (`///`) preceding functions, structs, traits, and constants:

```cmd
# Generate dark-mode, responsive HTML documentation
aks doc src/main.aks docs/api.html

# Generate GitHub Flavored Markdown documentation
aks doc src/main.aks docs/API.md
```

- **Styled Dark Mode**: HTML output styled with curated typography (Outfit & Fira Code), elegant glassmorphism, and responsive doc-cards.
- **Syntax Awareness**: Automatically indexes functions, parameters, struct schemas, traits, and module constants.

---

### 11. Terminal & HTML Syntax Highlighter (`aks highlight`)

Render syntax-highlighted code blocks with zero external dependencies:

```cmd
# Render syntax-highlighted code directly in the terminal
aks highlight main.aks

# Export standalone HTML with modern dark theme syntax styling
aks highlight main.aks code_preview.html
```

---

## Modern Language Showcase

Here is a brief tour of modern AKS idioms:

```aks
// 1. Top-Level Constants & Compile-Time Folding
const MAX_CONNECTIONS = 1000;
const API_VERSION = "v2.4.0";

// 2. Structs & Static Methods
struct ServerConfig {
    host: string;
    port: int;
    timeout_ms: int;
}

// 3. Error Propagation (?) on Option & Result
fn load_port(config_map: any) -> Result {
    let port = config_map.port?;   // Unwraps Ok/Some or early-returns Err/None
    return Ok(port);
}

// 4. Native Pattern Matching (match)
fn describe_status(code: int) -> string {
    match (code) {
        case 200 => { return "OK"; }
        case 404 => { return "Not Found"; }
        case 500 => { return "Internal Error"; }
        default  => { return "Unknown Status"; }
    }
}

// 5. Standard Collections (Set, Deque, PriorityQueue, LRUCache)
let cache = LRUCache(100);
cache.Put("auth_token", "xyz_session_123");
assert(cache.Get("auth_token") == "xyz_session_123");

let pq = PriorityQueue(); // Min-heap by default
pq.Push(40);
pq.Push(10);
assert(pq.Pop() == 10);

// 6. Namespace Resolution (::) & Static Calls
let clamped = Math::Clamp(125, 0, 100); // 100
let level = Logger::DEBUG();             // 0

// 7. Structured Logging
let logger = Logger("service", LOG_INFO, "json");
logger.Info("Server booted", { "port": 8080, "workers": 4 });

// 8. Composable Lazy Iterators
let evens_sum = lazy([1, 2, 3, 4, 5, 6, 7, 8, 9, 10])
    .Filter(fn(x) { return x % 2 == 0; })
    .Map(fn(x) { return x * 10; })
    .Sum(); // 300

// 9. Cooperative Async Concurrency & Cancellation
let cts = CancellationTokenSource();
let token = cts.Token();

let t1 = spawn fn() { TaskDelay(10); return 42; }();
let t2 = spawn fn() { TaskDelay(20); return 100; }();
let results = Task.WhenAll([t1, t2]);
print(f"Async results: {results}"); // [42, 100]

// 10. Region Memory Scopes & Arena Reset (0 leaks)
region (r) {
    let scratch = r.AllocArray(512);
    // Scratch buffer operations...
    r.Reset(); // Instant O(1) bulk reset
}

// 11. Tagged Unions / ADTs & Pattern Destructuring (:: and .)
enum Action {
    Quit,
    Move(int, int),
    Write(string)
};
let act = Action::Move(10, 25);
let summary = match (act) {
    case Action::Move(x, y) => f"Move to ({x}, {y})",
    case Action.Write(text) => f"Write: {text}",
    case Action::Quit       => "Quit"
};

// 12. Optional Chaining (?.) & Null Coalescing (??)
let user = { "profile": { "settings": { "theme": "dark" } } };
let theme = user?.profile?.settings?.theme ?? "light"; // "dark"
let missing = user?.profile?.avatar?.url ?? "default.png"; // "default.png"

// 13. High-Level HTTP/HTTPS Client
let res = Http.Get("http://httpbin.org/get");
if (res.status == 200) {
    let body_text = res.Text();
    let json_data = res.Json();
}
let post_res = Http.PostJson("http://httpbin.org/post", { "user": "aks", "id": 42 });

// 14. First-Class Regular Expressions
let rx = Regex("^[a-zA-Z0-9_]+@[a-zA-Z0-9.-]+\\.[a-zA-Z]{2,}$");
let is_valid = rx.IsMatch("user@example.com"); // true
let digits = Regex("\\d+");
let all_nums = digits.FindAll("order 102 items in batch 5"); // ["102", "5"]
let sanitized = digits.Replace("port 8080", "XXXX"); // "port XXXX"
let tokens = Regex("[\\s,]+").Split("one, two   three"); // ["one", "two", "three"]

// 15. Bare-Metal & Systems Hardware I/O Aliases
VolatileWrite(0x1000, 0xCAFEBABE);
let val = VolatileRead(0x1000);
OutPortByte(0x3F8, 0x41); // Serial COM1 UART output
let status = InPortByte(0x3FD);

// 16. Scoped Memory Arenas & Zero-Overhead Lifecycle
Arena.Scoped(fn(arena) {
    let buf = arena.Alloc(4096);
    // Work with contiguous high-speed scratch buffer
    // Memory automatically reclaimed upon function exit
}, 65536);

// 17. CSP Channel Concurrency (Go-style message passing)
let ch = Channel.New(10);
ch.Send("ping");
let msg = ch.Recv(); // "ping"
ch.Close();

// 18. Dynamic Functional Vectors
let vec = Vector.New();
vec.Push(10);
vec.Push(20);
vec.Push(30);
let doubled = vec.Map(fn(x) { return x * 2; }); // [20, 40, 60]
let evens = vec.Filter(fn(x) { return x % 20 == 0; }); // [20]

// 19. Object-Oriented Native FFI Interop
let lib = Ffi.Open("kernel32.dll");
let tick = lib.Call("GetTickCount");
lib.Close();

// 20. Function Parameter Pattern Destructuring
fn summarize_point((x, y): (int, int)) -> int { return x + y; }
fn format_user({ name, role }: { name: string, role: string }) -> string {
    return name + " (" + role + ")";
}
let pt_sum = summarize_point((10, 20)); // 30
let label = format_user({ name: "Alice", role: "admin" }); // "Alice (admin)"

// 21. Zero-Step Direct C Header Importing
import c "math_helpers.h";
let hypot = c_hypot(3.0, 4.0); // 5.0

// 22. Dynamic Trait Objects & Polymorphic Dispatch
trait Greeter { fn greet(name: string) -> string; }
struct FriendlyBot implements Greeter {
    greet: fn(string) -> string;
}
fn broadcast(speaker: dyn Greeter, target: string) -> string {
    return speaker.greet(target);
}
let bot = new FriendlyBot();
bot.greet = fn(n: string) -> string { return "Hello, " + n + "!"; };
let res = broadcast(bot as dyn Greeter, "World"); // "Hello, World!"

// 23. Taint-Verified Secret Vault & Blinded Encrypted RAM
let sh = SecretBind("service_signing_secret");
let verified = SecretVerifyEqual(sh, "service_signing_secret"); // constant-time + re-blinded
let digest = SecretHash(sh);
SecretDestroy(sh);

// 24. Ring-LWE BFV Homomorphic Encrypted Computation
let fhe = FheKeygen();
let enc_sum = FheAdd(FheEncrypt(fhe, 14), FheEncrypt(fhe, 6));
let enc_prod = FheMul(fhe, enc_sum, FheEncrypt(fhe, 9));
let plain = FheDecrypt(fhe, enc_prod); // 180 computed directly on ciphertexts
FheFree(fhe);

// 25. Offline CEGIS Program Synthesis & Static @realtime WCET Verification
let syn = SynthCegisFn([[0, 0, 0], [1, 0, 1], [1, 1, 4], [2, 3, 25]], 5, 3);
// syn[7] -> "((x + y) * (x + y))", syn[2] -> true (AKSPCC01 Ed25519 certified)
let wcet = WcetVerifyFn("fn tick(n: int): int { let mut s = 0; let mut i = 0; while (i < 16) { s = s + i; i = i + 1; } return s; }", "tick", 200);
// wcet[0] -> true (0 heap allocs, acyclic, bounded, ops <= budget)

// 26. Native @zkprove Execution Proof, @realtime, @dp & @ephemeral Compile-Time Guarantees
@zkprove
fn ZkLedgerChecksum(x: int, y: int): int { return (x * x) + y; }
let zk = ZkProveCall(ZkLedgerChecksum, [12, 66]); // Goldilocks AIR + Merkle proof (output=210)
ZkFreeProof(zk[0]);

@dp
fn PrivateRevenue(priv_val: int): float {
    let clamped = DpClamp(priv_val, 0, 50000);
    return DpReleaseLaplace(clamped, 50000.0, 0.25);
}

@ephemeral
fn TenantKeySession(eph_key: str): int {
    let h = EpochCreate();
    EpochStore(h, eph_key);
    let cert = EpochObliterate(h); // O(1) root-key wipe + Ed25519 AKSEPH01 erasure proof
    return cert[0] ? 1 : 0;
}

// 27. Deadlock-Free Multiparty Choreographies (Compile-Time Knowledge-of-Choice & EPP)
choreo OrderFlow(Client, Broker, Vault) {
    Client -> Broker : Request(int);
    Broker -> Vault : Authorize(int);
    choice Vault {
        Granted => { Vault -> Broker : Token(int); Broker -> Client : Ok(int); }
        Denied  => { Vault -> Broker : Reject(int); Broker -> Client : Fail(int); }
    }
}
let ch_res = ChoreoVerifyAndRun(OrderFlow, "Granted"); // valid=true, deadlock_free=true, msgs=4

// 28. DBSP Z-Set O(|Delta|) Incremental Equi-Join, Time-Travel Fork & Live Hot Upgrade
let dj = DbspJoinNew();
let step1 = DbspJoinStep(dj, [[1, 10, 1], [2, 20, 1]], [[1, 5, 1], [2, 5, 1]], true);
let step2 = DbspJoinStep(dj, [[2, 20, -1], [2, 100, 1]], [], true); // incremental retraction + update
DbspJoinFree(dj);
```

---

## Quick Start

### Clone the Repository

```bash
git clone https://github.com/aks-lang/aks-lang.git
cd aks-lang
```

### Windows x64 (MSVC)

```cmd
build.bat
build\tests\StaticModeTests.exe
test.bat
```

### Linux x64 (GCC / Clang / Make / CMake)

```bash
# Ubuntu / Debian build prerequisites
sudo apt-get update && sudo apt-get install -y gcc clang make cmake liburing-dev

# Build compiler, VM, LSP, formatter, linter, and libaks.so
bash build.sh
bash test.sh

# Or build with Make / CMake
make -j4
cmake -B build-cmake -DCMAKE_BUILD_TYPE=Release && cmake --build build-cmake --parallel
```

### macOS ARM64 (Apple Clang)

```bash
CC=clang bash build.sh
./build/aks --version
./build/tests/TestProtocols
```

### Docker

```bash
docker build -t aksruntime:latest .
docker run --rm aksruntime:latest --version
```

Generated artifacts in `build/`:
- `aks.exe` / `aks`: Primary compiler, VM/JIT runtime, and CLI toolchain.
- `aksls.exe` / `aksls`: Native Language Server Protocol (LSP) daemon.
- `aksfmt.exe` / `aksfmt`: Deterministic source formatter.
- `akslint.exe` / `akslint`: Static analyzer and linter.
- `aks.dll` / `libaks.so` / `libaks.dylib`: Shared embeddable runtime library.

---

## Repository Layout & Documentation

| Path | Description |
| :--- | :--- |
| [`src/`](src/) | Modular C11 compiler, `aksmir` optimizer, VM/JIT, verification/crypto engines, stdlib, and CLI toolchain (`123` files) |
| [`include/`](include/) | Public and internal runtime, AST, MIR, JIT, verification, and platform abstraction headers (`76` files) |
| [`tests/`](tests/) | Native C unit/verification/protocol tests (`StaticModeTests.c`: `103` checks, `BorrowCheckerTests.c`: `26` checks, `EcosystemTests.c`: `9` checks, `TestProtocols.c`) and AKS runtime suites |
| [`book/`](book/) | Complete 20-chapter technical reference book and appendices ([Master Index](book/README.md)) |
| [`editors/`](editors/) | Official VS Code extension (`LSP` + `DAP`) and Neovim Lua plugin |
| [`tree-sitter-aks/`](tree-sitter-aks/) | Tree-sitter grammar and syntax highlighting queries |
| [`deploy/`](deploy/) | Playground container configuration ([deployment guide](docs/playground-deploy.md)) |
| [`scripts/`](scripts/) | Semantic version management automation (`bump_version.py`, `bump_version.bat`) |

---

## Developer Tooling & CLI Reference

AKS ships with a complete toolchain out of the box:

| Command | Usage | Description |
| :--- | :--- | :--- |
| **`init`** | `aks init [name]` | Scaffolds a complete AKS project in current directory or target. |
| **`new`** | `aks new <name>` | Creates a new project directory with manifest, starter code, and tests. |
| **`build`** | `aks build [file.aks] [-o <out>] [--static]` | Compiles a standalone native executable or package bundle. |
| **`sbom`** | `aks sbom [output.json]` | Generates a CycloneDX 1.4 Software Bill of Materials with SHA-256 hashes. |
| **`run`** | `aks run <file.aks> [--sanitize=address,thread]` | Compiles and executes in memory via VM/JIT with memory/thread sanitizers. |
| **`watch`** | `aks watch <file.aks>` | Watches source file and hot-reloads on modification. |
| **`compile-exe`**| `aks compile-exe <file.aks> -o <out.exe>` | Generates a standalone native Windows executable. |
| **`compile-llvm`**| `aks compile-llvm <file.aks> -o <out.ll>` | Emits unboxed SSA LLVM Intermediate Representation. |
| **`compile-aot`**| `aks compile-aot <file.aks> -o <out> [--target c-code\|wasm]` | Emits standalone C99 / Wasm source from `aksmir`. |
| **`compile-nostd`**| `aks compile-nostd <file.aks> -o <out>` | Compiles freestanding C99/binaries with zero hosted libc dependencies. |
| **`static`** | `aks static build <file.aks> -o <out.exe>` | Direct LLVM IR compilation with zero VM overhead. |
| **`wasm`** | `aks wasm <file.aks> [-o <out.wasm>]` | Emits direct WebAssembly 1.0/WASI Preview 2 binary module with WIT metadata. |
| **`egraph`** | `aks egraph <file.aks> [--dump]` | Runs the Superblock E-Graph optimizer on lowered `aksmir`. |
| **`telescope`** | `aks telescope <file.aks> [--dump]` | Analyzes and folds polynomial/XOR loops into $O(1)$ closed-form MIR. |
| **`inverse`** | `aks inverse <file.aks> --fn <name> --target <val>` | Solves symbolic & reverse-mode adjoint inverse queries over MIR. |
| **`offload`** | `aks offload <file.aks> [--fn <name>] [-o <spv>] [--exec]` | Scores compute intensity, emits SPIR-V, and runs Vulkan compute pipelines. |
| **`pcc-emit`** | `aks pcc-emit <file.aks> [-o <cert.akspcc>]` | Generates an Ed25519-signed `AKSPCC01` Proof-Carrying Code certificate. |
| **`pcc-verify`** | `aks pcc-verify <file.aks> <cert.akspcc>` | Independently verifies MIR digest and algebraic witnesses against `AKSPCC01`. |
| **`ct-verify`** | `aks ct-verify <file.aks> [--harden]` | Audits secret-tainted branches/divisions and applies branchless masking. |
| **`prove`** | `aks prove <file.aks>` | Executes under ZK-VM trace and emits verified Goldilocks AIR + Merkle proof (`AKSZK01`). |
| **`timetravel`** | `aks timetravel <file.aks> [--fork <var=val>]` | Records reversible VM deltas/snapshots and branches live counterfactual execution. |
| **`choreo-check`** | `aks choreo-check <file.choreo>` | Verifies Knowledge-of-Choice & deadlock freedom via EPP and executes typestate FSMs. |
| **`worker`** | `aks worker [port] [--max <n>]` | Starts an authenticated TCP compute/teleportation worker daemon. |
| **`targets`** | `aks targets` | Displays supported cross-compilation target triples and CPU architectures. |
| **`profile`** | `aks profile <file.aks> [-o <out.svg>]` | Instruction profiling and interactive SVG execution flamegraph generation. |
| **`test`** | `aks test [file.aks] [--coverage[=lcov\|html]]` | Discovers and executes tests with text, LCOV, or HTML coverage reporting. |
| **`check`** | `aks check [file.aks]` | Static type checking and safety verification without execution. |
| **`bench`** | `aks bench [file.aks \| dir] [--save <out>]` | Statistical benchmarking with mean, median, stddev, p95/p99, and JSON export. |
| **`login`** | `aks login [token]` | Authenticates CLI with package registry using secure API token. |
| **`logout`** | `aks logout` | Clears stored registry authentication credentials. |
| **`fuzz`** | `aks fuzz [file.aks]` | Automated coverage-guided fuzz testing loop. |
| **`fmt`** | `aks fmt <file.aks>` | Formats source files to idiomatic styling conventions. |
| **`lint`** | `aks lint <file.aks>` | Enforces best practices, style rules, and safety checks. |
| **`dap`** | `aks dap <file.aks> [port]` | Starts Debug Adapter Protocol server for visual debugging. |
| **`pkg`** | `aks pkg <init\|add\|install\|run\|publish\|login>` | Built-in package manager with local and remote registry support. |
| **`bind`** | `aks bind <header.h> <output.aks>` | Auto-generates type-safe FFI bindings from C/C++ headers. |

### Editor Integrations & Grammars

- **Tree-sitter Grammar**: Official AST grammar located in [`tree-sitter-aks/`](tree-sitter-aks/) for tree-sitter enabled editors (Neovim, Helix, Emacs, Zed).
- **Visual Studio Code**: Extension located in [`editors/vscode/`](editors/vscode/) with syntax highlighting, language server protocol (`aksls`), and snippets.
- **Neovim**: First-class Lua plugin located in [`editors/neovim/`](editors/neovim/) providing syntax highlighting, filetype detection, LSP integration, health checks (`:checkhealth aks`), and built-in `:AksRun`, `:AksTest`, `:AksFmt`, and `:AksLint` commands.

---

## The AKS Textbook & Documentation

The repository includes a complete 20-chapter technical textbook located in the [`book/`](book/) directory:

- [Chapter 01: Introduction & Systems Architecture](book/Chapter%2001%20-%20Introduction.md)
- [Chapter 02: Language Basics & Lexical Structure](book/Chapter%2002%20-%20Language%20Basics%20and%20Primitive%20Types.md)
- [Chapter 03: Control Flow, Loops & Pattern Matching](book/Chapter%2003%20-%20Control%20Flow%20and%20Pattern%20Matching.md)
- [Chapter 04: Functions, Closures, Stack Frames & Error Handling](book/Chapter%2004%20-%20Functions,%20Closures%20and%20Error%20Handling.md)
- [Chapter 05: Collections, Structs & Object Architecture](book/Chapter%2005%20-%20Collections,%20Structs%20and%20Object%20Model.md)
- [Chapter 06: The AKS Type System & Static Mode](book/Chapter%2006%20-%20Type%20System%20and%20Static%20Mode.md)
- [Chapter 07: Memory Model, Ownership & Borrow Checker](book/Chapter%2007%20-%20Ownership,%20Borrowing%20and%20Memory%20Model.md)
- [Chapter 08: Concurrency, Async, Fibers & Parallelism](book/Chapter%2008%20-%20Concurrency,%20Async%20and%20Fibers.md)
- [Chapter 09: Lock-Free Concurrency & Memory Reclamation](book/Chapter%2009%20-%20Lock-Free%20Data%20Structures.md)
- [Chapter 10: Advanced Pure Data Structures](book/Chapter%2010%20-%20Advanced%20Pure%20Data%20Structures.md)
- [Chapter 11: Mathematics, Numerics & Scientific Computing](book/Chapter%2011%20-%20Mathematics,%20Numerics%20and%20Scientific%20Computing.md)
- [Chapter 12: Parsing, Serialization & Config Engines](book/Chapter%2012%20-%20Serialization,%20Formats%20and%20Config%20Engines.md)
- [Chapter 13: Cryptography & Security Engine](book/Chapter%2013%20-%20Cryptography%20and%20Security%20Engine.md)
- [Chapter 14: SIMD Hardware Acceleration & HPC](book/Chapter%2014%20-%20SIMD%20and%20Hardware%20Acceleration.md)
- [Chapter 15: Networking, Sockets & Web Protocols](book/Chapter%2015%20-%20Networking,%20Sockets%20and%20Web%20Protocols.md)
- [Chapter 16: Windows OS Kernel & Systems Integration](book/Chapter%2016%20-%20Windows%20OS%20Kernel%20and%20Systems%20Internals.md)
- [Chapter 17: Media, Graphics & Audio Subsystems](book/Chapter%2017%20-%20Media,%20Graphics%20and%20Audio%20Subsystems.md)
- [Chapter 18: Foreign Function Interface & Native Interop](book/Chapter%2018%20-%20Foreign%20Function%20Interface%20and%20Interop.md)
- [Chapter 19: Developer Tooling, Ecosystem & Internals](book/Chapter%2019%20-%20Developer%20Tooling%20and%20Ecosystem.md)
- [Chapter 20: Practical Cookbook & Real-World Projects](book/Chapter%2020%20-%20Cookbook%20and%20Real-World%20Projects.md)
- [Appendix A: Built-in & Standard Library API Reference](book/Appendix%20A%20-%20Complete%20Builtin%20and%20Standard%20Library%20API%20Reference.md)
- [Appendix B: Virtual Machine Instruction Set (ISA) Reference](book/Appendix%20B%20-%20Virtual%20Machine%20Instruction%20Set%20and%20Opcode%20Reference.md)
- [Appendix C: Compiler Flags & CLI Diagnostics](book/Appendix%20C%20-%20Compiler%20Flags,%20CLI%20Options%20and%20Diagnostics%20Reference.md)

Consolidated edition: [The AKS Book (Complete)](book/The%20AKS%20Book.md)

---

## Contributing, Security & Changelog

- [Architecture Overview](ARCHITECTURE.md)
- [Contributing Guidelines](CONTRIBUTING.md)
- [Security Policy](SECURITY.md)
- [Changelog](CHANGELOG.md)
- [Code of Conduct](CODE_OF_CONDUCT.md)

---

## Copyright & License

Copyright (c) 2026 **Anoop Kumar Sharma**.

This project is open-source software licensed under the **MIT License**. See [`LICENSE`](LICENSE) for the full license text.
