# Cross-build Python 2 for Windows 95/98 and Windows NT

This opt-in build produces one x86_32 Python 2 runtime for Windows 95 OSR 2.1,
Windows 98 SE, Windows NT 4 SP6, Windows 2000 SP4, and newer NT systems. It targets
an i686-class CPU with x87 floating point and no SSE/SSE2 requirement. The
regular Visual Studio build still defaults to `v90`.

## Build on a current Windows host

Use Python 3.10 or later to run the build script, and an i686 MinGW-w64
toolchain that targets the system **MSVCRT**, rather than UCRT. The toolchain
must include GCC, windres, objdump, as, objcopy and dlltool. No external
dependency source trees or previously built Python distribution are needed
for the core-only build. WinLibs GCC 16.2.0 i686 MSVCRT has been tested.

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

## Optional modules

The optional builds use bzip2 1.0.6, Berkeley DB 4.7.25, SQLite 3.28,
OpenSSL 1.0.2t, Tcl/Tk 8.5.19, and optional Tix 8.4.3. NT retains Unicode
DLL and database filenames, SQLite WAL and mapped reads, and native Tcl/Tk APIs;
the same binaries select the required fallbacks on Win9x.

`build_openssl.py` requires Perl, a POSIX shell and the usual shell utilities;
Git for Windows' `usr/bin` directory provides these. Both dependency recipes
print the generated prefix to pass to the main build. They adapt copies of the
vendor sources and preserve the originals.

```powershell
python PCbuild/legacy-nt/build_openssl.py --source externals/openssl-1.0.2t `
    --sysroot C:/Toolchains/mingw32 --tools-bin 'C:/Program Files/Git/usr/bin'
python PCbuild/legacy-nt/build_tcltk.py --tcl externals/tcl-8.5.19.0 `
    --tk externals/tk-8.5.19.0 --tix externals/tix-8.4.3.5 `
    --sysroot C:/Toolchains/mingw32
python PCbuild/legacy-nt/build.py --toolchain C:/Toolchains/mingw32/bin `
    --output PCbuild/obj/universal --ctypes --msi `
    --bzip2 externals/bzip2-1.0.6 --bsddb externals/bsddb-4.7.25.0 `
    --sqlite3 PATH/TO/SQLITE --openssl PATH/TO/OPENSSL/PREFIX `
    --tcltk PATH/TO/TCLTK/PREFIX
```

Each dependency option can be left out to skip its modules.

Prebuilt dependencies also work if they use the same MSVCRT. `--openssl` expects
`include/openssl`, `libssl.a` and `libcrypto.a`. For Windows 95, first apply
`openssl-1.0.2t.patch`, which `build_openssl.py` does not need because it makes
the same change itself. `--tcltk` expects the Tcl, Tk and X11 headers in
`include`, the import libraries in `lib`, the DLLs in `bin`, and the script
directories in `lib`. Its DLLs must not have a PE TLS directory.

Keep the entire `bin` directory together, including the `tcl` subtree.
The optional dependency recipes adapt copies of their source trees.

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
- Unicode DLL paths and registry string values must round-trip through the
  active ANSI code page. Values that would require replacement characters
  raise `UnicodeError` before overwriting registry data. Python 2's registry
  API remains ANSI-based on NT as well.

## Win9x build and extension constraints

Windows 95 needs a compatible system MSVCRT, TCP/IP, Winsock 2 and the
regular Microsoft CryptoAPI components used by `os.urandom`. No compatibility
layer such as KernelEx is required. NT console process-group signaling is
unavailable on Win9x.

Windows 95 rejects DLLs with a PE TLS directory. The build omits it for its
C DLLs and verifies that result. Extensions must also avoid PE TLS variables
and callbacks and use a matching CRT/32-bit time_t ABI. The packaged SDK
includes `libs/mingw_no_tls.o`; link that object when building a MinGW
extension for Windows 95 without PE TLS variables or callbacks.

The experimental `--arch i486` option selects system CRT math imports to avoid
i686 x87 instructions in the toolchain runtime. Build any external libraries
for the same instruction set. This does not qualify execution on a physical
486; the default remains i686 with x87 and no SSE/SSE2 requirement.

Python 2 still uses byte-string command-line arguments, environment variables
and extension-import paths on Windows. A Unicode Python 3 process interface
is outside this compatibility model.

## Optional module constraints

- The optional SQLite build selects its Windows backend at runtime. NT
  retains Unicode filenames, write-ahead logging and memory-mapped reads.
  Win9x uses ANSI filenames and seek-based file I/O, and does not advertise
  WAL or mapped reads. Windows 95 retains the fallback for the Windows
  UTF-8 conversion APIs. Database filenames on 9x must round-trip through
  the system file code page. SQLite may report `MemoryError` when that
  conversion fails. The generated SQLite source keeps both I/O backends;
  its capability tables and mmap limits are restricted only on Win9x.
- `--ctypes` builds `_ctypes` and `_ctypes_test` with the bundled libffi.
  Windows 95 provides `GetErrorInfo` in OLEAUT32. The MinGW link order
  selects that import library first.
- The Windows 95 guest lacks CRYPT32. `_ssl` can use an explicit CA file
  and OpenSSL's default paths there. The Win95 OpenSSL patch is needed
  for reading certificate files because its Windows APIs lack CP_UTF8.
- File-backed Berkeley DB passed on all four guests. Its replication
  manager requires `SignalObjectAndWait`, which Windows 95 lacks.
- The consolidated GUI dependency is Tcl/Tk 8.5.19 with optional Tix 8.4.3,
  including ttk. Runtime API adapters retain NT Unicode paths while providing
  ANSI fallbacks on 9x. The recipe fixes the ANSI/DBCS path validator,
  empty/backward text searches and theme string maps, and omits PE TLS from
  Tcl, Tk and Tix. The earlier Tcl/Tk 8.4.20 prefix remains usable, but lacks
  ttk and is not used by the complete-package smoke check. The build uses
  the vendor Windows source lists with `HAVE_NO_SEH`; Tk needs Windows
  headers before X11's `ControlMask` definition and `OEMRESOURCE` for bitmap
  constants.
  [Tcl on Windows](https://www.tcl-lang.org/faq/tclwin.htm)
- The optional `_msi` extension needs usable Windows Installer and
  Cabinet libraries. The Windows 98 guest passed its UUID probe.
  Neither library loaded in the tested Windows 95 guest.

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
focused regression tests when unavailable. The regression-suite notes below
describe the full runner and platform-specific cases.

When all optional dependencies, including Tcl/Tk 8.5.19 and Tix 8.4.3,
are included, also run:

```bat
python.exe -E -B smoke.py --optional
```

This checks compression, SSL context creation, ctypes callbacks, SQLite and
Berkeley DB storage, and a brief Tk/ttk/Tix event loop. The focused universal
regression module also checks NT Unicode DLL loading and SQLite capabilities.

## Pip and SDK packaging

The build adapts copies of Python 2's bundled pip and setuptools wheels,
replacing their console and GUI script launchers and updating wheel RECORD
hashes. The source wheels remain unchanged. The launchers support both appended
ZIP entry points and setuptools sidecar scripts, using wide process APIs on
NT and lossless ANSI paths on Win9x. Application-data lookup falls back through
shell APIs, the registry and environment on older systems.

The package also includes SDK headers and `libs/libpython27.a`. Its generated
`Include/pyconfig.h` selects `Py_LEGACY_WINDOWS` and 32-bit CRT `time_t`, matching
the interpreter. Distutils defaults to MinGW for a GCC-built interpreter and
retains MSVC selection for an MSVC-built interpreter. The regular Visual Studio
build still defaults to `v90`. Extensions intended for Windows 95 must also
link `libs/mingw_no_tls.o` and avoid PE TLS variables and callbacks.

From a writable local copy of the package, run:

```bat
python.exe -E -B smoke_pip.py
```

This creates an independent copy in a path with spaces and an accented
character, bootstraps pip offline, installs a local wheel, checks console and
GUI entry points and a setuptools `develop` launcher, and uninstalls the wheel.
No network package index is used. Python 2 has no standard-library `venv`
module; this check uses a copied interpreter with its own installation prefix.

The bundled Python-2-compatible pip and setuptools retain their bundled
versions. Upgrading from an external wheel installs that wheel's own launchers
and API requirements. This does not make Python-3-only packages installable on
Python 2. Installer integration remains separate.

## Regression-suite portability

Build with `--test-modules` and run from a writable local copy of the complete
`bin` directory. The full regression command is:

```bat
python.exe -E -m test.regrtest -x test_startfile
```

Run without `-B`: import/cache tests need to write bytecode. `test_startfile`
is excluded from unattended runs because it starts scripts through desktop
file associations and can display dialogs. GUI and network tests remain
resource-gated; enable their resources explicitly when testing those facilities.

On Win9x, keep working and temporary directories within the DOS path limit
described above. `test_popen` also needs an interpreter path without spaces,
as it does upstream.

The test suite accounts for these platform limits:

- FAT modification times have two-second resolution. Tests skip dates that
  the filesystem cannot store, including pre-1980 dates on Win9x. Maildir's
  reread test needs directory modification-time updates, which Win9x lacks.
- Winsock options exposed by the SDK can be unavailable at runtime. Older
  services files can omit HTTP; address-lookup tests use an available service.
  The unused-port helper avoids the exclusive-address reservation behavior
  observed on NT 4 and Windows 2000.
- Win9x has no NT console process-group signals or HKEY_PERFORMANCE_DATA.
  NT 4's command processor ignores the argument to `exit`, so the popen
  return-code test uses a Python child there.
- Registry tests respect Win9x's 255-character key names and Windows 95's
  value-size limit. Early registry MIME tables may omit PNG, and Windows 95
  can lack Windows Installer.

Earlier complete-package runs exercised the full suite on Windows 95 OSR 2.1,
Windows 98 SE, NT 4 SP6 and Windows 2000 SP4. Failing modules were fixed or
marked for specific system limits, then rerun. One Windows 95 suite run froze;
the active test passed after a restart and the cause was not established.
Guest runs without a compiler skip tests that build extensions. These earlier
runs are separate from the focused checks used when restructuring the commits.

A focused Windows 11 run of 14 regression modules passed, including `test_ast`
and `test_windows_universal`, using current test sources and the consolidated
MinGW runtime. The guest matrix was not repeated for this test/documentation
cleanup.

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
* The cross-build packages compatible pip launchers and SDK headers/import
  libraries. Installer integration remains separate.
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

A fresh MinGW build with all optional-module options passed the core and
optional smoke checks on Windows 11, plus the universal, Win9x, SQLite,
ctypes, SSL, bzip2, MSI, Tcl, hashlib, and Berkeley DB regression modules.
It used compatible prebuilt OpenSSL and Tcl/Tk dependency prefixes.

On Windows 11, the packaging build passed offline pip bootstrap, local wheel
installation/uninstallation, console/GUI and setuptools sidecar launcher
checks, and the distutils regression module. A test extension built using the
packaged SDK imported successfully with 32-bit `time_t` and no PE TLS directory.

Selected host or guest checks are not full-suite or release qualification.
Each NT 5/NT 6 release needs its own validation; results on NT 4, Windows
2000 and current Windows do not qualify every intermediate release.
