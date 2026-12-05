## Summary
<!-- Briefly explain what this PR changes and why. -->

## Type of Change
- [ ] Bug fix
- [ ] Feature / architectural enhancement
- [ ] Performance optimization
- [ ] Build / CI / documentation

## Verification Checklist
- [ ] All modified or new `src/*.c` files remain $\le 3,500$ LOC and all build files (`build.bat`, `build.sh`, `Makefile`, `CMakeLists.txt`, `builddebug.bat`) are synchronized if files were added/removed
- [ ] Zero compiler warnings under MSVC `/WX` and GCC/Clang `-Werror`
- [ ] Executed `StaticModeTests` (`38 Passed, 0 Failed`)
- [ ] Executed Windows (`test.bat`) and/or POSIX (`bash test.sh`) verification suites with 0 leaks
- [ ] Cleaned generated build artifacts before committing (`clean.bat` / `bash clean.sh`)
