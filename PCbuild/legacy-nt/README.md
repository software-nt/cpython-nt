# Cross-build Python 2 for Windows NT 4, NT 5, and NT 6

This opt-in build produces an x86_32 Python 2 runtime for Windows NT 4 SP6,
Windows 2000 SP4, and newer NT systems, including current Windows. It targets
an i686-class CPU with x87 floating point and no SSE/SSE2 requirement. The
regular Visual Studio build still defaults to `v90`.

## Build on a current Windows host

Use Python 3.10 or later to run the build script, and an i686 MinGW-w64
toolchain that targets the system **MSVCRT**, rather than UCRT. The toolchain
must include GCC, windres and objdump. No external dependency source trees
or previously built Python distribution are needed.

From the repository root:

```powershell
python -B PCbuild/legacy-nt/build.py --toolchain C:/Toolchains/mingw32/bin --test-modules
```

Build products are under `PCbuild/obj/nt-runtime`; the runnable package is
in `bin`. Use `--output PATH` for an isolated build and `--jobs N` to set the
number of compiler processes. The package contains the interpreter DLL,
console and windowed executables, standard library, and native modules that
do not require external dependencies. `--test-modules` includes `_testcapi`
and the test library with its fixtures on disk. Otherwise the standard
library is stored in `python27.zip`.

The build derives its core and module source lists from the regular MSVC
project files. It emits PE operating-system/subsystem versions of 4.0 and
checks that the core uses MSVCRT rather than UCRT. Extensions built for the
regular MSVC runtime must not be mixed with this package.

## Runtime behavior

`Py_LEGACY_WINDOWS` enables the separate CRT compatibility configuration.
The same NT executable retains Unicode filesystem operations and uses
newer APIs where available at runtime:

* `time.time()` uses `GetSystemTimePreciseAsFileTime` when available and
  `GetSystemTimeAsFileTime` otherwise. NT 4's `time.clock()` uses wrap-tracked
  ticks because its counter and reported performance-counter frequency can
  disagree. Other NT releases retain their performance counter.
* `os.stat`, `os.fstat`, and `os.utime` use FILETIME and signed 64-bit Unix
  seconds independently of the CRT. UTC and local date conversions can also
  use the Win32 calendar/time-zone APIs outside the CRT's range. The CRT
  boundary remains 32-bit `time_t`; this does not change its ABI.
* Socket name/address lookup uses the native Winsock APIs when available,
  with the MinGW compatibility implementation on older NT. `socket.has_ipv6`
  reports whether the running system can create an IPv6 socket. Newer
  address-lookup flags are exposed on NT versions that support them.
* The old CRT receives explicit locale-name validation, x87 precision
  control, and more accurate gamma-function intermediate calculations.
  `sys.getwindowsversion()` uses `RtlGetVersion` when available, preserving
  service-pack information on systems whose native query omits it.

The regular Python 2 extension-loader search order is preserved: the
extension's directory, system locations, and `PATH`. Its checked absolute
path and saved load-error handling come from the prerequisite fixes.

## Checks

Copy the entire `bin` directory to a writable local directory on the target:

```bat
python.exe -E -B smoke.py
python.exe -E -B -m unittest -v test.test_windows_nt
```

The second command requires a `--test-modules` package. The smoke check covers
startup, hashing, compression, entropy, threads, Unicode files, wide file
timestamps, clocks, loopback sockets, redirected child processes and
multiprocessing. Optional system facilities and modules are skipped by the
focused regression tests when unavailable. General test-suite portability
changes belong in a separate patch.

## Platform limits and scope

* NT 4 needs SP6, Winsock 2, a compatible `MSVCRT.DLL`, and the regular
  Microsoft CryptoAPI components used by `os.urandom`. Dependencies and
  filesystem support apply independently of the Windows version number.
* CRT-backed functions retain their runtime's numeric, locale and time-range
  limits. Filesystem timestamp range and resolution also depend on the volume.
* Wide local-time conversions use the active Windows time-zone transition
  rules. A CRT `TZ` override is supported only inside the CRT's range.
  Unspecified DST chooses standard time for repeated or skipped local times.
* NT 4's tick counter can recover only wraps observed between clock calls;
  intervals of 49.7 days or more without a call cannot be recovered.
* SSL, SQLite, ctypes, external compression libraries, Berkeley DB, Tcl/Tk,
  pip/ensurepip integration, and Windows 9x support are separate patches.
  Native builds with older MSVC/SDK versions need their own validation;
  compiler compatibility is preserved without claiming those builds passed.

The NT-only package passed the smoke check and focused NT regressions on
NT 4 SP6, Windows 2000 SP4, and Windows 11. Windows 11 also passed the time,
datetime, math, complex-math, and platform regression modules. The regular
MSVC Win32 build passed the selected NT and file-timestamp tests.

Selected host or guest checks are not full-suite or release qualification.
Each NT 5/NT 6 release needs its own validation; results on NT 4, Windows
2000 and current Windows do not qualify every intermediate release.
