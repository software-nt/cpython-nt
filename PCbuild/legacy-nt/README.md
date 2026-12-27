# Cross-build CPython for Windows NT 4, NT 5, and NT 6

This opt-in build produces an x86_32 Python runtime for Windows NT 4 SP6,
Windows 2000 SP4, and newer NT systems, including current Windows. It uses
an i686-class CPU without requiring SSE or SSE2. The regular Windows build
and its toolchain defaults are unchanged.

## Build on a current Windows host

Install Python 3.10 or later, Visual Studio with the x64 C++ toolchain and
Windows SDK, and LLVM with Clang, LLD, and llvm-nm. Supply an i686 MinGW-w64
**MSVCRT** sysroot, including its windres resource compiler. Prebuilt
libraries for the regular MSVC build use a different CRT and cannot be
mixed with this runtime.

For example, from the repository root:

```powershell
$msbuild = 'C:/Program Files/Microsoft Visual Studio/18/Community/MSBuild/Current/Bin/amd64/MSBuild.exe'
$llvm = 'C:/Program Files/Microsoft Visual Studio/18/Community/VC/Tools/Llvm/x64/bin'
$sysroot = 'C:/Toolchains/mingw32'
python -B PCbuild/legacy-nt/build.py --msbuild $msbuild --llvm-bin $llvm --sysroot $sysroot --test-modules
```

The host MSVC freezer generates the frozen Python modules. Clang compiles
the target sources against the MSVCRT sysroot, and LLD emits PE binaries
with operating-system and subsystem versions of 4.0. Build products and
logs are under `PCbuild/obj/nt-runtime`; the runnable package is in `bin`.
No previously built Python distribution or virtual machine is required.

The package includes the standard-library sources, the interpreter DLL,
the console and windowed executables, Stable ABI forwarding DLLs, and the
native modules that do not need external dependency source trees.
`--test-modules` also includes the test library, native C API and extension
loading tests, and `_testembed.exe`. Test extensions are placed beside the
executable so embedding tests can override `platlibdir`.

## Runtime API selection

`_Py_LEGACY_WINDOWS` enables this separate build configuration. It retains
older CRT and Windows entry points at the import boundary. Compatibility
functions resolve newer APIs at runtime and use them when available, with
fallbacks or explicit unsupported-operation errors on older kernels.
`_Py_LEGACY_UNIVERSAL` enables the runtime selection for Winsock and IP
Helper APIs; it does not select a separate operating-system-specific
executable. The same NT package is intended to run on NT 4 and current NT.

The compatibility code covers entropy, clocks, stack bounds, file metadata
and timestamps, paths, environment variables, Unicode conversions, console
input, process creation, extension loading, sockets, registry operations,
and runtime queries used by the standard library. Native extension loading
uses the modern loader search flags when available. On older NT it uses
an absolute path with `LOAD_WITH_ALTERED_SEARCH_PATH`.

File timestamps use signed 64-bit seconds and Windows FILETIME conversions
independently of the CRT. The CRT boundary still uses 32-bit `time_t`.
Conversions performed by the CRT remain subject to its range and locale
limitations; widening file timestamps does not widen that ABI.

## Checks

Copy the entire `bin` directory to a writable local directory on the target
system, then run:

```bat
python.exe -E -B smoke.py
python.exe -E -B -m unittest -v test.test_windows_nt
```

The smoke check exercises startup, Unicode, files, entropy, threads,
clocks, loopback sockets, child processes, multiprocessing, and asyncio.
The regression module checks that runtime selection retains NT Unicode
and modern networking, long-path, WMI, and performance-query capabilities.
Tests for optional system facilities skip when those facilities are absent.

The package also supports running relevant upstream tests. Some test
fixtures assume newer Windows features or a newer CRT; general test-runner
adaptations are separate from the runtime implementation. Passing selected
checks is not full-suite or release qualification for every NT version.

## Platform limits

* The target needs Winsock 2, CryptoAPI, `MSVCRT.DLL`, and `SHLWAPI.DLL`
  with the wide-character path functions. Use the regular Microsoft system
  updates and runtime components for the target Windows installation.
* On NT 4 the monotonic/performance clock uses wrap-tracked ticks because
  its performance counter can disagree with its reported frequency.
* The asyncio proactor needs newer overlapped I/O APIs. When `_overlapped`
  cannot load on older NT, asyncio selects its socket-based selector loop.
  The selector loop does not provide the proactor's pipe/subprocess support.
* Before Vista, redirected standard streams require general handle
  inheritance. The default subprocess behavior accounts for this. An
  explicit request to combine redirection with restricted inheritance is
  reported as unsupported rather than silently inheriting extra handles.
* Hard links, symbolic links, junctions, volume enumeration, and extended
  file metadata depend on the kernel and filesystem. Unsupported operations
  report errors; they are not emulated with a different filesystem object.
* WMI must be installed and registered. NT 4 does not bundle it. The module
  reports ImportError when the WMI locator is unavailable.
* The cross-build does not enable the experimental remote debugger, JIT, or
  free-threaded configuration. These configurations need separate validation.
* Third-party modules such as SSL, SQLite, ctypes, compression libraries,
  and Tcl/Tk require separate dependency-build support. Pip, venv launchers,
  installer integration, and Windows 9x support are outside this patch.

The NT-only package has passed the smoke checks, selected NT regression
tests, wide-file-timestamp checks, and redirected-handle checks on NT 4 SP6,
Windows 2000 SP4, and Windows 11. The normal MSVC x64 build has also passed
the selected regression tests. NT 6 releases need their own validation;
running on NT 4 and current Windows does not qualify every intermediate
release. The CPU floor, CRT ABI, filesystem limits, and availability of
system components apply independently of the Windows version number.
