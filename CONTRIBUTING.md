# Contributing to `aks-lang`

Thank you for your interest in contributing to **AKS**. All contributions are accepted under the **MIT License** ([`LICENSE`](LICENSE)).

## Development Environment

### Supported Toolchains
- **Windows x64:** Visual Studio 2022/2026 MSVC (`cl.exe`), run via `build.bat` / `test.bat`
- **Linux x64 (Ubuntu/Debian):** `gcc` or `clang`, `make`, `cmake`, and `liburing-dev` (optional `io_uring` acceleration)
- **macOS ARM64 (Apple Silicon):** Xcode Command Line Tools (`clang`), run via `CC=clang bash build.sh`

## Building & Running Tests

### Windows (MSVC)
```cmd
build.bat
build\tests\StaticModeTests.exe
test.bat
clean.bat
```

### Linux / macOS (GCC / Clang / Make / CMake)
```bash
bash build.sh
bash test.sh
make clean && make -j4
bash clean.sh
```

```bash
# CMake alternative
cmake -B build-cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build-cmake --parallel
```

## Coding & Repository Standards

1. **Zero Compiler Warnings (`-Werror` / `/WX`):**
   Every C translation unit must compile warning-free under MSVC (`/W3 /WX`) and GCC/Clang (`-Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function`).
2. **Module Size Discipline ($\le 3,500$ LOC):**
   Keep all `src/*.c` source files at or below **3,500 lines of code**. When adding substantial functionality, split cohesive submodules and declare cross-module internal prototypes cleanly in `include/*_internal.h` or the domain header.
3. **Synchronize All Build Manifests:**
   Whenever adding, renaming, or removing a `.c` file under `src/`, update **all five** build definitions in lockstep:
   - `build.bat`
   - `build.sh`
   - `Makefile`
   - `CMakeLists.txt`
   - `builddebug.bat`
4. **No Memory Leaks & Clean Working Tree:**
   Runtime tests check `Memory diagnostics: all runtime references clean. 0 leaks.` Always run `clean.bat` / `bash clean.sh` so compiled binaries, `.obj`/`.o`, `.pdb`, `.akscache/`, and temporary test outputs never pollute commits.
5. **Cross-Platform Portability:**
   Guard OS-specific code (`#ifdef _WIN32` / `#else`) via [`include/aks_plat.h`](include/aks_plat.h), and match `uint64_t *` / fixed-width pointer signatures identically across MSVC (LLP64) and Unix (LP64).

## Pull Request Workflow

1. Fork or branch from `main` cleanly.
2. Add focused regression coverage in `tests/StaticModeTests.c` or `tests/*.aks`.
3. Run `StaticModeTests` and the platform test suite (`test.bat` / `test.sh`).
4. Certify your contribution under the inbound = outbound MIT license and Developer Certificate of Origin (DCO) by signing commits (`git commit -s` / `Signed-off-by:`).
5. Complete the checklist in [`.github/PULL_REQUEST_TEMPLATE.md`](.github/PULL_REQUEST_TEMPLATE.md).
