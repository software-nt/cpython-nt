# Cross-build CPython for Windows NT and Windows 95/98

This opt-in cross-build produces one x86_32 runtime for Windows 95
OSR2.1, Windows 98 SE, Windows NT 4 SP6, Windows 2000 SP4, and newer NT
systems. It requires an i686-class processor and uses 32-bit CRT `time_t`.
The guest needs the Microsoft system updates and runtime components that
provide Winsock 2, CryptoAPI, `MSVCRT.DLL`, and `SHLWAPI.DLL` with the
wide-character path APIs. Windows 9x needs Winsock 2 and the Microsoft
runtime updates. The default build selects NT or Win9x APIs at runtime;
copy the same package to each system. `--universal` explicitly selects
this default. `--nt-only` and `--win9x` retain the older diagnostic
configurations for comparison.

The regular Windows build and its toolchain defaults are unchanged. The
cross-build does not require SSE or SSE2. Installed Python filenames retain
upstream names.

## Diagnostic profiles

`--nt-only` omits the Win9x fallbacks. `--win9x` includes them but omits
universal dispatch for optional dependencies such as SQLite and Zstandard.
Both retain runtime selection for NT socket APIs. Their products are
`cross`/`bin` and `cross-win9x`/`bin-win9x`, respectively, under
`PCbuild/obj/nt-runtime`. The default uses `cross-universal` and
`bin-universal`.

## Build on a current Windows host

Install Python 3.10 or later, Visual Studio with the x64 C++ toolchain and
Windows SDK, and LLVM with Clang, LLD, and llvm-nm. Supply an i686 MinGW-w64
**MSVCRT** sysroot, including its windres resource compiler. Prebuilt
libraries for the regular MSVC build use a different CRT and cannot be
mixed with this runtime. The universal and Windows 9x builds also need
`llvm-objcopy` for the DOS timestamp helper.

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
logs are under `PCbuild/obj/nt-runtime`; the default package is in
`bin-universal`.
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
executable. The universal package selects NT or Win9x APIs at runtime.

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

Copy the entire `bin-universal` directory to a writable local directory on
the target system, then run:

```bat
python.exe -E -B smoke.py
python.exe -E -B -m unittest -v test.test_windows_nt test.test_windows_universal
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
  and Tcl/Tk require the optional dependency inputs below. The build includes
  venv launchers and adapts the bundled pip wheel; installer integration
  remains separate.

The NT-only package has passed the smoke checks, selected NT regression
tests, wide-file-timestamp checks, and redirected-handle checks on NT 4 SP6,
Windows 2000 SP4, and Windows 11. The normal MSVC x64 build has also passed
the selected regression tests. NT 6 releases need their own validation;
running on NT 4 and current Windows does not qualify every intermediate
release. The CPU floor, CRT ABI, filesystem limits, and availability of
system components apply independently of the Windows version number.

## Optional dependencies

Supply source trees or locally built prefixes for the optional modules.
These are the source packages used to validate the recipes. The regular
`Platforms/Windows/get_externals.bat` may fetch newer dependency versions.

| Option | Module | Validated source package |
| --- | --- | --- |
| `--zlib-ng <source-directory>` | Built-in `zlib` and compressed wheel support | `zlib-ng-2.2.5` |
| `--bzip2 <source-directory>` | `_bz2` | `bzip2-1.0.8` |
| `--xz <source-directory>` | `_lzma` | `xz-5.8.1.1` |
| `--zstd <source-directory>` | `_zstd` | `zstd-1.5.7` |
| `--mpdecimal <source-directory>` | `_decimal` | `mpdecimal-4.0.0` |
| `--sqlite <source-directory>` | `_sqlite3` and `sqlite3.dll` | `sqlite-3.53.4.0` |
| `--libffi <source-directory>` | `_ctypes` and `_ctypes_test` | `libffi-3.4.4` |
| `--openssl <build-prefix>` | `_ssl`, `_hashlib`, and OpenSSL DLLs | `openssl-3.5.9` |
| `--tcltk <build-prefix>` | `_tkinter`, Tcl/Tk DLLs and scripts | `tcl-8.5.19.0`, `tk-8.5.19.0` |

Pass the libffi 3.4.4 source tree for `--libffi`. The PCbuild externals
script can fetch it with `--libffi-src`. The prebuilt libffi binaries
used by the regular MSVC build use a different CRT.

### Build OpenSSL

Use an unmodified OpenSSL 3.5.9 source tree; the included patch targets
that version. The legacy dependency build
uses GCC from the i686 MSVCRT toolchain, MSYS2 Bash, Perl and GNU make,
and GNU patch. Git for Windows provides `usr/bin/patch.exe`.

```powershell
python -B PCbuild/legacy-nt/build_openssl.py --source externals/openssl-3.5.9 --sysroot $sysroot --msys-bin 'C:/Program Files/msys64/usr/bin' --patch 'C:/Program Files/Git/usr/bin/patch.exe'
```

Run the script from a Windows terminal. It patches a copy of the source
under `PCbuild/obj/nt-runtime`
and prints the prefix to pass to `build.py --openssl`. Use the same
prefix for NT and Windows 9x. The SSL and hashing extensions share
the same `libcrypto-3.dll`.

### Build Tcl/Tk

Use the `tcl-8.5.19.0` and `tk-8.5.19.0` source trees from CPython's
`cpython-source-deps` repository and the i686 MSVCRT toolchain's `gcc`
and `windres` tools.

```powershell
python -B PCbuild/legacy-nt/build_tcltk.py --tcl externals/tcl-8.5.19.0 --tk externals/tk-8.5.19.0 --sysroot $sysroot
```

Pass the printed prefix to `build.py --tcltk` for either target. The
legacy package looks up Tcl and Tk scripts in `lib/tcl8.5` and
`lib/tk8.5`. Keep these directories beside `python.exe` when copying
the package to a guest. The build compiles a patched copy of Tk's text
search implementation so exact searches advance past empty matches and
stop at line boundaries when searching backwards. The Tcl build also
patches ANSI filename validation on Windows 9x so high bytes and
double-byte characters in the active code page can pass through.

## Optional-component checks

With the optional dependencies enabled, `smoke.py` also checks compression
round trips, SSL context defaults, ctypes callbacks, decimal arithmetic,
SQLite file contents and filenames, and Tk widgets and an event-loop timer.
The Tk check requires an interactive Windows desktop.

`test.test_windows_universal` checks Unicode DLL loading on NT, SQLite's
NT/Win9x VFS selection and Zstandard worker capabilities. Build with
`--test-modules` to include the native test extensions needed by these cases.
Module-specific ctypes, SSL and Tcl/Tk regression tests accompany their
implementations. Shared test-runner behavior on older Windows is described below.

## Venv and pip packaging

The cross-build packages console and windowed venv redirectors under
`Lib/venv/scripts/nt`. It also adapts a copy of the bundled pip wheel and
embeds compatible console and GUI script launchers in that copy. The source
wheel is unchanged. Keep `pythonw.exe` beside `python.exe` in the package.

The cross-built launchers omit their own Windows job-object setup. The
regular MSVC venv launchers retain upstream job-object handling.

With `zlib` enabled, run these checks from a writable local copy of the package:

```bat
python.exe -E -B smoke.py
python.exe -E -B smoke_pip.py
```

The first check creates a venv and starts its console and windowed
interpreters. The pip check creates a venv with pip, installs an offline
test wheel, runs its console and GUI entry points, and uninstalls it.
On the tested Windows 95 guest, bootstrap from an optical image stalled;
the same package completed the check from the local disk.

## Running the test suite

Build with `--test-modules` to add the native C API, Argument Clinic,
buffer, console, and extension-loading test modules and the
`_testembed.exe` test executable. Universal builds also include `Lib/test`
and keep test extensions beside the executable for embedding tests that
override the DLL directory. The smoke test loads the `abi3` and
`abi3t` sample extensions and exercises their C functions and types.
Keep `pythonw.exe` beside `python.exe` in test installations. `test_venv`
launches the windowed interpreter, and a missing `pythonw.exe` makes the
venv redirector display a modal dialog.

Run `python.exe -E -B -m unittest -v test.test_windows_universal` to check
runtime API selection. It covers NT Unicode arguments and paths, modern
long paths and networking, socket sharing, WMI, performance queries,
SQLite VFS capabilities, and Zstandard workers. NT-only cases skip on
Win9x, and newer API cases skip on old NT. Optional dependencies must be
built to exercise their cases.

From a writable local package, start with a sequential selection:

```bat
python.exe -E -B -m test --timeout=300 test_support test_script_helper test_windows_nt test_windows_universal
```

Run `python.exe -E -B -m test --timeout=300` for the full suite. Optional
components and OS capabilities determine which tests can run. Keep the
test selection, skip counts, OS version, architecture and dependency inputs
with each result; selected checks do not qualify every intermediate Windows
release. Resource-intensive checks remain opt-in through `-u`.

Use a temporary test directory near the drive root when running
`test_pathlib` on legacy Windows. Its deep directory fixtures can
exceed `MAX_PATH` when the test runner starts under a long workspace path.

## Windows 9x limits

- The package includes built-in `unicodedata` and `mmap`, the standard-library sources,
  and `_asyncio`, `_multiprocessing`, `_queue`, `_socket`, `_uuid`,
  `_zoneinfo`, `select`, `pyexpat`, `_elementtree`, and `winsound` as
  native extensions.
- The universal package includes `_wmi` for NT systems with a registered WMI
  provider. It uses OleAut32 to convert scalar properties to text.
  Properties that cannot be converted to a scalar string are empty.
- The OS entropy adapter uses BCrypt when available. Its older-system
  fallback reuses a CryptoAPI provider; repeatedly reopening the provider
  can fail on Windows 98.
- On Windows 9x, `winsound.PlaySound()` converts filenames and sound aliases
  to the ANSI code page. In-memory WAV data is passed as bytes.
- On Windows 95 and 98, named mappings use the ANSI code page. The build
  shares compatible unnamed mappings and refuses to resize a file with
  another known local view. Cross-process views remain subject to the
  OS's mapping behavior. Windows 9x refuses to rename a file with a live
  view, including if the original descriptor was closed with `trackfd=False`.
  The Clang/MinGW build uses `mmap` without structured exception handling.
- `faulthandler` installs its C signal handlers on all targets. The Windows
  vectored exception handler requires an OS that provides that API.
- The universal socket extension retains IPv6, Hyper-V address handling,
  and interface name/index lookup where the OS provides the required APIs.
  Address resolution uses the Winsock SDK's runtime compatibility layer.
  It preserves the Unicode protocol-info ABI when sharing sockets, translating
  to ANSI only when calling Win9x Winsock. Windows 9x cannot query socket
  handle inheritance through
  `GetHandleInformation`; `socket.get_inheritable()` can raise Windows
  error 120. Sends to a closed UDP port can leave the next receive waiting
  for data instead of reporting an ICMP reset on legacy Winsock.
- On the four legacy targets, `asyncio` uses the Windows selector event
  loop. It supports sockets. Async subprocesses and pipe transports
  still require the proactor loop. The included `_overlapped` extension
  and the proactor work when running the package on Windows 11.
  The tests limit concurrent loopback connections on legacy Windows to
  avoid exhausting Winsock buffers and use larger TCP buffers to keep the
  fallback sendfile tests within their timeout.
- Windows 2000 can reject a TCP bind to a recently released ephemeral
  port with `WSAEADDRINUSE`. This affects asyncio tests that reserve and
  release a port before starting the server. Binding the server directly
  to port 0 lets Winsock allocate the port in the same operation.
- Named IANA time zones require TZif data from `tzdata` or a configured
  `TZPATH`, as on other Windows builds.
- Windows 9x multiprocessing uses anonymous pipes for `Pipe`, `Queue`
  and `SimpleQueue`. One pipe carries each direction of a duplex
  connection. `Listener` defaults to IPv4 loopback. Explicit `AF_PIPE`
  listeners require an NT-family kernel. `recv()` detects when the last
  writer closes, but `poll()` and `wait()` cannot detect EOF on an empty
  anonymous pipe because `PeekNamedPipe` reports zero bytes in both states.
  On Windows 9x, `os.set_blocking()` cannot switch an anonymous pipe to
  nonblocking mode. Blocking reads still return EOF when all writers close.
- The 200-worker multiprocessing stress test requires `-u cpu` on Windows 9x,
  NT 4, and Windows 2000. Windows 2000 can reject new workers with a quota
  error.
- On old NT versions, pending overlapped I/O can be canceled only from the
  issuing thread. The legacy build uses `CancelIo` when `CancelIoEx` is absent.
- Windows 9x process IDs can have the high bit set. `os.kill()` accepts
  the unsigned PID from `subprocess.Popen.pid` and the signed PID from
  `os.getpid()`.
- Legacy builds read the Win32 environment for `os.reload_environ()`.
  Deletion clears both the CRT and Win32 copies. Python uses the Win32
  environment directly for hidden drive entries such as `=C:`.
  On Windows 9x, the kernel can leave a variable with its first letter
  stripped when it deletes the last entry. Reloading sees the entries
  that Win32 reports, including any such leftover entry.
- On Windows 9x, `subprocess` can redirect standard streams for Win32
  programs with the default `close_fds=True`. The kernel
  passes the three standard handles even when general handle inheritance is
  disabled. With `shell=True`, Python passes the command to `COMMAND.COM`
  without the outer quotes used for `cmd.exe`.
  A redirected `COMMAND.COM` regression timed out under Agent Access Worker
  on Windows 98. Redirected DOS-shell execution needs further investigation;
  the tested Win32 child-process path works independently of it.
  On NT 4 and Windows 2000, `subprocess` defaults to `close_fds=False` when
  redirecting a standard stream. The child inherits other inheritable
  handles as well. With unchanged standard streams the default is
  `close_fds=True`. Explicit `close_fds=True` with redirection requires
  extended startup attributes and raises `NotImplementedError` on those
  NT versions. Explicit handle lists also require extended startup
  attributes and raise `NotImplementedError` on the four legacy targets.
  Windows 9x also requires child arguments, paths, and environment values
  to round-trip through the ANSI code page. This applies to `subprocess`,
  `os.spawn*()` and `os.exec*()`.
- On Windows 9x, `os.dup()` creates a non-inheritable handle at duplication
  time and preserves the CRT text and append modes. This uses the x86
  MSVCRT low-level I/O table to read the original modes. The kernel does not
  expose handle inheritance queries or updates. `os.get_inheritable()` can
  raise Windows error 120 even for a non-inheritable file opened by `open()`.
  `os.dup2(..., inheritable=False)` raises the same error before replacing the
  destination descriptor. The regression test helper counts CRT descriptors
  directly on these systems.
- On Windows 9x, `os.chmod()` can change the read-only attribute by path.
  Changes by file descriptor, including `os.fchmod()`, require handle-based
  attribute updates and raise Windows error 120 on these systems.
- The OS tests inspect and change NTFS DACLs directly on NT 4 and Windows
  2000, and use the native process handle count for the leak check.
  Windows 9x skips these checks because it lacks persistent ACLs on its
  local filesystems and does not expose a process handle count.
- Legacy file copies use `CopyFileExW` on NT and `CopyFileA` on Win9x
  when `CopyFile2` is unavailable. Win9x paths must round-trip through the
  ANSI code page.
- On NT 4, `os.link()` uses native NT file information to create hard links
  on NTFS. Windows 9x does not provide hard links.
- On Windows 9x, `os.getlogin()` reads the login name through the ANSI
  account API. Overlong directory paths in `os.mkdir()`, `os.chdir()`,
  `os.listdir()` and `os.scandir()` raise Windows error 206.
- Where the volume path API is absent, Python determines the volume from the
  drive or UNC share root. Windows 2000 can enumerate volume GUIDs. It lacks
  the API for listing all mount paths for a GUID, so `os.listmounts()`
  raises Windows error 120. On NT 4 and Win9x, `os.listvolumes()` also raises
  this error. `os.listdrives()` works on all four targets.
- Where the long path API is absent, Python expands short names with
  directory queries. This fallback is limited to `MAX_PATH`.
- Windows NT 4 and Windows 9x lack junction support. `_winapi.CreateJunction()`
  raises Windows error 50 on those systems before creating the destination.
- When Windows 9x cannot open a directory handle, `os.stat()` reads
  directory metadata by name and queries the volume serial for `st_dev`.
  At a drive root, the attribute fallback can report the directory type
  even when timestamps are unavailable. NT-style volume device names
  such as `\\.\C:` are unavailable on Windows 9x.
- On Windows 95 and 98, directory `os.utime()` uses the DOS long-filename
  API through `PYUTIME.COM`. Keep the helper beside `python316.dll`. Each
  invocation uses a writable temporary directory for its request and reply.
  The temporary directory's short path must fit in the DOS command tail.
  FAT stores directory write times at two-second resolution and access
  dates at one-day resolution. Some VFAT versions deny access-date changes
  even when the write time can be set. The helper still attempts the write
  time, and Windows 95 may continue to report the current access date
  through `os.stat()`.
  The tested VFAT drivers round-trip write times through 2106-02-07
  06:28:14 UTC. Python rejects later values because the drivers can
  report success and subsequently return a zero timestamp.
- `os.stat()`, `os.fstat()`, and `os.utime()` use 64-bit Windows file
  timestamps. NTFS on NT 4 and Windows 2000 supports timestamps outside the
  CRT's 32-bit `time_t` range. File systems still determine the timestamp
  range and precision they can store.
- On Windows 95 and 98, replacing an existing file through `os.replace()`
  raises `FileExistsError` and preserves both files. The shell move API
  can remove the destination before discovering that the source is locked.
  This also limits same-volume `Path.move()` when the target already exists.
- On Windows 95 and 98, stream `socket.send()`, `socket.recv()`, and
  `socket.recv_into()` with default flags perform I/O in chunks of at most
  16 KiB to avoid `WSAENOBUFS`. `socket.sendall()` sends the full buffer by
  repeating the operation.
- On NT 4 and Windows 2000, `os.path.realpath()` can recover the name of an
  open disk file or directory when its backing volume has a matching DOS
  drive mapping. On Windows 95 and 98, it uses directory queries to
  recover the stored spelling and expand short names within the ANSI
  path limit.
- Windows 95 and 98 reject the `\\?\` extended-path prefix for
  filesystem operations. `os.listdir()` and `os.stat()` reject that prefix; `glob` returns no match.
- On Windows 9x, `ntpath.abspath()` follows the ANSI full-path
  normalizer for DOS devices, repeated UNC separators, and trailing
  periods and spaces. Non-strict `realpath()` keeps the unresolved
  tail of a path on an empty removable drive.
- Console aliases can depend on console attachment on older NT systems.
  On NT 4, reopening `CONIN$` and `CONOUT$` for subprocess redirection
  can give the child invalid console handles. An attached child can
  inherit the console's own standard handles and use their separate code
  pages.
  The Win9x guests lack the `\\.\CON` alias and named pipe server support.
- The compiler and AST recursion tests use 30,000 expression links on
  Windows 95. The tested OSR2.1 guest stalls when compiling the standard
  500,000-link input. At 30,000 links the tests can still check that Python
  raises `RecursionError` on these expressions.
- The fallback for `msvcrt` wide console I/O uses UTF-16 console records on
  NT and the active console code pages on Win9x. On Win9x, `putwch()`
  raises `OSError` for characters the output code page cannot represent.
- Startup uses the supplied executable path when handle-based path
  resolution is unavailable. Older path-combination fallbacks are limited
  to `MAX_PATH`; modern NT uses its native PathCch APIs. The universal
  executables embed upstream's manifest for OS version reporting and long
  paths (which also require the system's `LongPathsEnabled` setting).
- When run on Windows 9x, the universal build converts supported filesystem and registry operations
  through the system ANSI code page. Paths that cannot round-trip through the
  code page raise an error. An individual `PYTHONPATH` entry that exceeds
  `MAX_PATH` can prevent startup. The MIME type reader also uses ANSI registry
  APIs. Windows 9x does not enforce directory ACLs,
  including those requested with `os.mkdir(..., 0o700)`.
- On Windows 9x, `winreg` key names, value names, and string data must
  round-trip through the system ANSI code page. The tested registries
  accept ASCII key and value names up to 255 characters and report a
  last-write time of zero in `QueryInfoKey()`. `DeleteKey()` checks for
  subkeys before calling the native delete operation. A concurrent
  registry writer can change the tree between those calls.
  The tested Windows 95 registry accepts 16,300-byte values and rejects
  16,384-byte values.
- On NT 4 and Windows 2000, the fallback for `winreg.DeleteTree()` operates
  on local registry keys and opens symbolic links directly.
- Code page 65001 (UTF-8) uses Python's decoder before Vista. Its encoder
  falls back to strict UTF-16 conversion when Windows lacks code page
  65001 or rejects the strict conversion flag.
- The tested NT 4 and Windows 9x installations lack native code pages 42,
  708, 932, and 20106. Windows 95 also lacks native code page 65000
  (UTF-7). Python's bundled `cp932` and `utf-7` codecs are available.
- For native UTF-7 decoding, the legacy build retries with room for one
  UTF-16 code unit per input byte when the system's size query
  underestimates the buffer needed. The native decoder on the tested NT 4
  and Windows 98 installations maps the invalid raw byte `0xff` to U+FFFF.
- The native CP1252 table on the tested Windows 95 OSR2.1 installation
  decodes byte `0x80` as U+0080 and cannot encode the euro sign.
  Python's built-in `cp1252` codec maps the euro sign to `0x80`.
- Windows 9x uses millisecond waits for `time.sleep()` and Win32 TLS slots
  for thread-local storage in the core DLL. Its process and thread CPU-time
  APIs are unavailable. Pre-epoch `localtime()` and `mktime()` use the
  configured time zone's transition rules on 9x. These systems supply
  a single set of rules rather than year-by-year historical data.
- NT 4 uses the kernel tick count for `time.monotonic()` and
  `time.perf_counter()`. The tested NT 4 performance counter ran much
  faster than its reported frequency. The tick clock has timer-tick
  resolution and extends the 32-bit counter across wraps observed by
  the process.
- The legacy build formats `%Y` and `%G` with a minimum of four digits and
  provides `%C`, `%D`, `%e`, `%F`, `%g`, `%h`, `%n`, `%R`, `%T`, `%t`,
  `%u`, and `%V`.
  Locale-specific formatting still uses the legacy CRT. The legacy
  build removes leading zeros from decimal code pages before passing
  them to MSVCRT. On NT 4 and Windows 9x, the resulting code page field
  is limited to eight bytes, the maximum those CRTs can parse safely.
  UTF-8 locales require CRT support. Python's UTF-8 codec is available
  independently of the selected locale.
  On Windows 95 and 98, locale-aware collation outside the C locale
  uses the selected ANSI code page. Characters that cannot be encoded
  in that page can compare equal after replacement.
- The legacy build implements `math.fma()` in software with a single
  binary64 rounding step. The build output includes the license for the
  code adapted from musl. Real and complex tangent reduce angles in
  fixed-point arithmetic before calling the CRT on the reduced angle.

## Optional-component limits

- The legacy build bundles a pip wheel with older shell folder lookup and
  Win32 4.0 console and GUI script launchers. Pip uses its bundled CA set if
  the system certificate APIs required by truststore are unavailable. On
  Windows 9x, the wheel installer generates `RECORD` once because these
  systems cannot rename a file over an existing destination. Upgrading pip
  from an external wheel installs that wheel's own launcher and API support.
- On Windows 95 and 98, `ENV\Scripts\activate.bat` and `deactivate` use
  `COMMAND.COM` syntax. Activation uses the ANSI code page for the script
  and an 8.3 path for the `Scripts` entry in `PATH`. Prompt characters that
  the code page or batch syntax cannot represent are replaced with `?`.
  Start `COMMAND.COM /E:4096` if activation runs out of environment space.
- The optional Tcl/Tk 8.5.19 build uses Tk's script implementations of the
  common dialogs on Windows 9x. Tcl's separately built DDE and registry
  packages and the Win16 helper for Tcl pipelines are outside this bundle.
  `PhotoImage.data("gif")` uses Tk 8.5's file encoder and requires a writable
  temporary directory.
  On Windows 9x, the interactive prompt uses blocking reads when stdin is a
  pipe so it can detect EOF. Tk callbacks require an explicit event loop
  while the prompt waits for input from that pipe.
  The legacy build adds the text widget's undo and redo availability queries
  and layout synchronization commands to Tk 8.5. It also adds the native
  font chooser, which uses the Windows ANSI code page on Windows 9x and
  the Unicode dialog on NT. The canvas supports rotated text and exports
  it to PostScript. The `<<WidgetViewSync>>` virtual event requires newer Tk.
  On the tested Windows 95 guest's 16-color display, Tk reports the nearest
  palette color for named colors. This affects the color chooser's RGB test.
- If the legacy system lacks the Windows certificate store APIs,
  `ssl.enum_certificates()` and `ssl.enum_crls()` raise
  `NotImplementedError`. A default TLS client context still requires
  certificate and hostname verification. It uses OpenSSL's default
  verify paths, which can be set with `SSL_CERT_FILE` or `SSL_CERT_DIR`.
  A caller can also supply a CA bundle explicitly. OpenSSL filenames
  on Windows 9x must round-trip through the ANSI code page.
- SQLite selects its NT or synchronous Win9x VFS at runtime in the
  universal build. Write-ahead logging and memory mapping require NT.
  Database paths on 9x must round-trip through the file API's code page.
  SQLite can report a failed filename conversion as `MemoryError`.
- Zstandard workers require Windows condition variables. The universal
  build enables workers when those APIs are available and reports
  single-threaded parameter bounds on older systems.
- On these loaders, the default `ctypes` search for an unqualified DLL
  checks the executable's directory, its `DLLs` subdirectory and the
  Windows system directory. DLL dependencies follow the legacy Windows
  search order, even when `winmode` restricts the primary DLL.
  An absolute path with only `LOAD_LIBRARY_SEARCH_SYSTEM32` raises Windows
  error 120 because the old loader cannot confine its dependencies to the
  system directory.
  `os.add_dll_directory()` raises Windows error 120 when the OS lacks
  that API. Windows 9x also requires DLL paths to round-trip through the
  ANSI code page.
  On Windows 9x, `ctypes.util.dllist()` gets module paths through Toolhelp
  using the system ANSI code page.
  The Clang/MinGW build does not translate structured exceptions raised
  by foreign functions into Python exceptions.
