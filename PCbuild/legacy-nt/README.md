# Cross-build CPython for Windows NT 4 and Windows 2000

This opt-in startup build targets x86_32 Windows NT 4 SP6 and Windows 2000
SP4. It requires an i686-class processor and uses 32-bit CRT `time_t`.
The guest needs the Microsoft system updates and runtime components that
provide Winsock 2, CryptoAPI, `MSVCRT.DLL`, and `SHLWAPI.DLL` with the
wide-character path APIs. Use the same package on both guests.

## Build on Windows 11

Install Python 3.10 or later, Visual Studio with the x64 C++ toolchain and
Windows SDK, and LLVM with Clang, LLD, and `llvm-nm`. Extract an i686
MinGW-w64 **MSVCRT** toolchain to use as the target sysroot. This build was
developed with Visual Studio 2026, MSYS2 Clang 22.1.8, and the WinLibs
16.2.0-r3 i686 MSVCRT sysroot.

From the repository root, supply the three local tool paths. For example:

```powershell
$msbuild = 'C:/Program Files/Microsoft Visual Studio/18/Community/MSBuild/Current/Bin/amd64/MSBuild.exe'
$llvm = 'C:/Program Files/msys64/clang64/bin'
$sysroot = 'C:/toolchains/winlibs-i686-msvcrt/mingw32'
python -B PCbuild/legacy-nt/build.py --msbuild $msbuild --llvm-bin $llvm --sysroot $sysroot
```

The build runs the repository's MSVC freezer project on the host, then
compiles the target interpreter with Clang and links PE 4.0 binaries with
LLD. Its import mappings live in `build.py`. No guest reports, previously
built CPython binaries, or Agent Access Worker installation are needed to
build. Build products and logs are under `PCbuild/obj/legacy-nt`.

## Test on a guest

Copy the contents of `PCbuild/obj/legacy-nt/bin` to a guest directory.
Run this command from that directory:

```bat
python.exe -E -B smoke.py
```

The smoke test checks startup with `site` enabled, JSON, named Unicode
escapes, file reads and metadata, OS entropy, thread start and join, and
sleep. It prints the OS version and exits with status 0 on success.

## Current limits

- The package includes the core, built-in `unicodedata`, and an uncompressed
  standard-library ZIP. Optional extension modules, including `mmap` and
  `zlib`, and the stable ABI forwarding DLLs are outside this configuration.
- Some missing APIs have fallbacks. Calls to the unimplemented imports
  listed in `build.py` print the API name and terminate with exit status 78.
  This covers paths such as selective process handle inheritance and several
  registry and volume operations.
- Startup uses the supplied executable path when handle-based path
  resolution is unavailable. Path combination is limited to `MAX_PATH`.
- The build targets the NT family. Windows 95 and 98 need separate runtime
  changes.
