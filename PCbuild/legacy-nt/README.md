# Cross-build Python 2 for Windows 95/98 and Windows NT

This opt-in build produces one x86_32 Python 2 runtime for Windows 95 OSR 2.1,
Windows 98 SE, Windows NT 4 SP6, Windows 2000 SP4, and newer NT systems. It targets
an i686-class CPU with x87 floating point and no SSE/SSE2 requirement. The
regular Visual Studio build still defaults to `v90`.

## Build on a current Windows host

Use Python 3.10 or later to run the build script, and an i686 MinGW-w64
toolchain that targets the system **MSVCRT**, rather than UCRT. The toolchain
must include GCC, windres, objdump, as, objcopy and dlltool. No external
dependency source trees or previously built Python distribution are needed.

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
The same executable retains NT Unicode filesystem operations and uses
newer APIs where available at runtime:

* `time.time()` uses `GetSystemTimePreciseAsFileTime` when available and
  `GetSystemTimeAsFileTime` otherwise, with a calendar conversion on Windows
  95, which lacks both exports. NT 4's `time.clock()` uses wrap-tracked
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

## Windows 95 and 98

- The Python APIs with an ANSI fallback accept Unicode paths that
  round-trip through the active Windows ANSI code page. The native
  capability flag `os.path.supports_unicode_filenames` remains false.
  Wide-only APIs and native extensions that call wide file APIs directly
  need their own compatibility work. The code page 1252 probes covered
  file opens, directory operations, attribute queries, file timestamps,
  absolute paths, and `os.startfile`.
- FAT volume roots have no directory entry to read for timestamps.
  On Windows 95 the `stat` fallback reports the drive's directory mode
  and leaves unavailable fields at zero. FAT write times have two-second
  resolution and access times have date-only resolution. The MinGW build
  includes `PYUTIME.COM` to update directory access/write times using DOS
  long-filename services, since Win32 directory handles do not support this
  operation on 9x. Keep that helper beside `python27.dll`. It uses a temporary
  request directory and requires DOS execution and a representable OEM path
  or short filename. Native MSVC builds without `Py_WIN9X_DOS_UTIME` keep the
  original directory access-denied behavior. The runtime rejects FAT dates
  beyond its verified unsigned-32-bit seconds range before changing a file;
  it also rejects pre-1980 directory dates. VFAT's calendar treats 2100 as a
  leap year; the bridge matches that conversion when packing DOS dates.
  Both 9x guests rejected regular-file timestamps from 1900 and 1969.
  [Microsoft File Times](https://learn.microsoft.com/en-us/windows/win32/sysinfo/file-times)
- For a few seconds after a program sets a file's times explicitly, VFAT on
  Windows 98 does not update the modification time on later writes. Python can
  then reuse a stale `.pyc` if a source file is rewritten in that interval.
  Win9x also leaves a directory's modification time unchanged when its contents
  change, so `mailbox.Maildir` can miss messages added by another program.
- DOS programs, including `COMMAND.COM`, hang when the 8.3 form of the current
  directory exceeds the DOS path limit of about 64 characters. This affects
  `os.system`, `os.popen` and `subprocess` with `shell=True`. The `platform`
  module reads the version through Win32 and does not start a DOS session.
- Default-flag stream socket calls transfer at most 16 KiB at a time on 9x,
  where Winsock can reject larger buffers. `sendall` still sends everything.
- `_winreg.DeleteKey` refuses a key that has subkeys, as on NT; the 9x system
  call would delete the whole tree. `_winreg.ExpandEnvironmentStrings` uses
  the ANSI system call. Registry key names are limited to 255 characters.
- The local named pipe server API fails on both tested 9x guests.
  `multiprocessing.Pipe` and `multiprocessing.Queue` use anonymous pipes
  on 9x. Queues serialize writes across each message. A duplex
  connection's `fileno()` returns its read handle.
  After the last writer closes, `recv()` and `recv_bytes()` can read
  EOF. `poll()` checks for buffered data because `PeekNamedPipe`
  reports an empty pipe both before and after the last writer closes.
  `multiprocessing.connection.Listener` defaults to a TCP loopback
  socket. Explicit `AF_PIPE` addresses require named pipe support.
  A Winsock connection shared across processes can lose EOF if the
  original socket closes before the duplicate.
  [Microsoft KB Q198663](https://jeffpar.github.io/kbarchive/kb/198/Q198663/)
- Win9x permits fewer simultaneous mappings of the same file than NT. The
  runtime shares compatible unnamed mappings within a process and rejects
  resizing while another local view is open, preserving those views. This
  cannot remove the filesystem and cross-process restrictions imposed by 9x.
- Unicode registry string values must round-trip through the active ANSI code
  page. Values that would require replacement characters raise `UnicodeError`
  before overwriting registry data. Python 2's registry API remains ANSI-based
  on NT as well.

## Win9x build and extension constraints

Windows 95 needs a compatible system MSVCRT, TCP/IP, Winsock 2 and the
regular Microsoft CryptoAPI components used by `os.urandom`. No compatibility
layer such as KernelEx is required. NT console process-group signaling is
unavailable on Win9x.

Windows 95 rejects DLLs with a PE TLS directory. The build omits it for its
C DLLs and verifies that result. Extensions must also avoid PE TLS variables
and callbacks and use a matching CRT/32-bit time_t ABI. SDK packaging and
third-party dependency adapters are separate changes.

The experimental `--arch i486` option selects system CRT math imports to avoid
i686 x87 instructions in the toolchain runtime. Build any external libraries
for the same instruction set. This does not qualify execution on a physical
486; the default remains i686 with x87 and no SSE/SSE2 requirement.

Python 2 still uses byte-string command-line arguments, environment variables
and extension-import paths on Windows. A Unicode Python 3 process interface
is outside this compatibility model.

## Checks

Copy the entire `bin` directory to a writable local directory on the target:

```bat
python.exe -E -B smoke.py
python.exe -E -B -m unittest -v test.test_windows_nt
```

The second command requires a `--test-modules` package and targets NT.
For Windows 9x, use:

```bat
python.exe -E -B -m unittest -v test.test_win9x test.test_windows_universal
```

The smoke check covers startup, hashing, compression, entropy, threads,
code-page filenames on 9x and Unicode filenames on NT, wide file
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
  and pip/ensurepip integration are separate patches.
  Native builds with older MSVC/SDK versions need their own validation;
  compiler compatibility is preserved without claiming those builds passed.

The same MinGW-built package passed the smoke check and applicable focused
runtime regressions on Windows 95 OSR 2.1, Windows 98 SE, NT 4 SP6, Windows 2000
SP4, and Windows 11. The guest copies were checked against SHA-256 manifests
and loaded their native modules from that package. The 9x checks included
directory timestamps through 2106, shared mappings, stream sockets, registry
operations, queue producers, code-page filename round trips, and rejection
of unrepresentable filenames. The Japanese-code-page case was skipped on the
Western-code-page guests. The core package omits ctypes, so tests requiring
it were skipped.

Windows 11 also passed the time, datetime, math, complex-math, and platform
regression modules with the matching test-only extension present. The regular
MSVC Win32 build passed the focused runtime tests on Windows 11 as well.

Selected host or guest checks are not full-suite or release qualification.
Each NT 5/NT 6 release needs its own validation; results on NT 4, Windows
2000 and current Windows do not qualify every intermediate release.
