# Cross-build CPython for legacy Windows

This opt-in startup build targets x86_32 Windows NT 4 SP6 and Windows 2000
SP4. It requires an i686-class processor and uses 32-bit CRT `time_t`.
The guest needs the Microsoft system updates and runtime components that
provide Winsock 2, CryptoAPI, `MSVCRT.DLL`, and `SHLWAPI.DLL` with the
wide-character path APIs. Use the same NT package on both guests. Add
`--win9x` to build a separate package for Windows 95 OSR2.1 and Windows
98 SE with Winsock 2 and the Microsoft runtime updates.

## Build on Windows 11

Install Python 3.10 or later, Visual Studio with the x64 C++ toolchain and
Windows SDK, and LLVM with Clang, LLD, and `llvm-nm`. Extract an i686
MinGW-w64 **MSVCRT** toolchain to use as the target sysroot. The Windows 9x
build also needs `llvm-objcopy` for its DOS timestamp helper. This build was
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
LLD. It places `python3.dll` and `python3t.dll` beside the core DLL to
forward Stable ABI exports. Their x86_32 import libraries are in the
`cross` or `cross-win9x` build directory. The compatibility import
mappings live in `build.py`. No guest reports, previously built CPython
binaries, or Agent Access Worker installation are needed to build.
Build products and logs are under `PCbuild/obj/legacy-nt`.

Supply source trees for any optional dependencies you want to build.
Use the versions listed in `PCbuild/get_externals.bat` and the Tcl/Tk
sources listed below.

| Option | Module |
| --- | --- |
| `--zlib-ng <source-directory>` | Built-in `zlib` and compressed standard-library ZIP |
| `--bzip2 <source-directory>` | `_bz2` |
| `--xz <source-directory>` | `_lzma` |
| `--zstd <source-directory>` | `_zstd` |
| `--mpdecimal <source-directory>` | `_decimal` |
| `--sqlite <source-directory>` | `_sqlite3` and its sibling `sqlite3.dll` |
| `--libffi <source-directory>` | `_ctypes` and `_ctypes_test` |
| `--openssl <legacy-build-prefix>` | `_ssl`, `_hashlib`, and their OpenSSL DLLs |
| `--tcltk <legacy-build-prefix>` | `_tkinter`, Tcl/Tk DLLs, and their script libraries |

Pass the libffi 3.4.4 source tree for `--libffi`. The PCbuild externals
script can fetch it with `--libffi-src`. The prebuilt libffi binaries
used by the regular MSVC build use a different CRT.

### Build OpenSSL

Use the unmodified OpenSSL 3.5.9 source fetched by
`PCbuild/get_externals.bat --openssl-src`. The legacy dependency build
uses GCC from the i686 MSVCRT toolchain, MSYS2 Bash, Perl and GNU make,
and GNU patch. Git for Windows provides `usr/bin/patch.exe`.

```powershell
python -B PCbuild/legacy-nt/build_openssl.py --source externals/openssl-3.5.9 --sysroot $sysroot --msys-bin 'C:/Program Files/msys64/usr/bin' --patch 'C:/Program Files/Git/usr/bin/patch.exe'
```

Run the script from a Windows terminal. It patches a copy of the source
under `PCbuild/obj/legacy-nt`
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

## Test on a guest

Copy the contents of `PCbuild/obj/legacy-nt/bin` for NT or
`PCbuild/obj/legacy-nt/bin-win9x` for Windows 9x to a guest directory.
Run this command from that directory:

```bat
python.exe -E -B smoke.py
```

The smoke test checks startup with `site` enabled, JSON, named Unicode
escapes, file reads and metadata, OS entropy, threads, sleep, and the
packaged native extensions. It exchanges data over IPv4 loopback and
checks child-process exit status, arguments, environment, working
directory, and redirected streams. It creates a virtual environment and
starts both the console and windowed interpreter inside it.
On Windows 9x it also checks strict
ANSI conversion for paths and child arguments and opens a registry key.
It prints the OS version and exits with status 0 on success.
The `_tkinter` smoke check uses a Windows desktop for widgets and an event
loop timer.

With `zlib` enabled, run `python.exe -E -B smoke_pip.py` from the package
directory to check pip. This creates a virtual environment with the bundled
wheel, installs an offline test wheel, exercises its console and GUI entry
points, and uninstalls it.
Use a local copy of the package for this test on Windows 95. On the tested
guest, installing from an optical image stalled during pip bootstrap, while
the same package completed the test from the local disk.

Build with `--test-modules` to add the native C API, Argument Clinic,
buffer, console, and extension-loading test modules and the
`_testembed.exe` test executable. The smoke test loads the `abi3` and
`abi3t` sample extensions and exercises their C functions and types.
Keep `pythonw.exe` beside `python.exe` in test installations. `test_venv`
launches the windowed interpreter, and a missing `pythonw.exe` makes the
venv redirector display a modal dialog.

Use a temporary test directory near the drive root when running
`test_pathlib` on legacy Windows. Its deep directory fixtures can
exceed `MAX_PATH` when the test runner starts under a long workspace path.

## Current limits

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
- The package includes built-in `unicodedata` and `mmap`, the standard-library ZIP,
  and `_asyncio`, `_multiprocessing`, `_queue`, `_socket`, `_uuid`,
  `_zoneinfo`, `select`, `pyexpat`, `_elementtree`, and `winsound` as
  native extensions.
- The NT package includes `_wmi` for systems with a registered WMI
  provider. It uses OleAut32 to convert scalar properties to text.
  Properties that cannot be converted to a scalar string are empty.
- The legacy build reuses a CryptoAPI provider for the operating system
  random number generator. Repeatedly reopening the provider can fail
  on Windows 98.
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
- On Windows 9x, `winsound.PlaySound()` converts filenames and sound aliases
  to the ANSI code page. In-memory WAV data is passed as bytes.
- On Windows 95 and 98, named mappings use the ANSI code page. The build
  shares compatible unnamed mappings and refuses to resize a file with
  another known local view. Cross-process views remain subject to the
  OS's mapping behavior. Windows 9x refuses to rename a file with a live
  view, including if the original descriptor was closed with `trackfd=False`.
  The Clang/MinGW build uses `mmap` without structured exception handling.
- The legacy Zstandard build uses the dependency's single-threaded
  compression mode. Python threads can still use the module.
- If the legacy system lacks the Windows certificate store APIs,
  `ssl.enum_certificates()` and `ssl.enum_crls()` raise
  `NotImplementedError`. A default TLS client context still requires
  certificate and hostname verification. It uses OpenSSL's default
  verify paths, which can be set with `SSL_CERT_FILE` or `SSL_CERT_DIR`.
  A caller can also supply a CA bundle explicitly. OpenSSL filenames
  on Windows 9x must round-trip through the ANSI code page.
- SQLite uses its synchronous Win9x VFS in the Windows 95 and 98 build.
  SQLite's Windows write-ahead logging and memory mapping require its NT
  VFS. Database paths on 9x must round-trip through the file API's code page.
  SQLite can report a failed filename conversion as `MemoryError`.
- `faulthandler` installs its C signal handlers on all targets. The Windows
  vectored exception handler requires an OS that provides that API.
- The legacy socket extension uses Winsock 2 and supports IPv4.
  IPv6, Hyper-V sockets, and interface name/index lookup are unavailable
  in this build. Windows 9x cannot query socket handle inheritance through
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
  programs and `COMMAND.COM` with the default `close_fds=True`. The kernel
  passes the three standard handles even when general handle inheritance is
  disabled. With `shell=True`, Python passes the command to `COMMAND.COM`
  without the outer quotes used for `cmd.exe`.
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
  filesystem operations. The tests check that `glob` returns no match
  for that prefix and that `os.listdir()` and `os.stat()` reject it.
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
- On old loaders, Python uses an absolute extension path and the altered
  Windows DLL search order. This lets extensions find sibling DLLs.
  The legacy loader can also search the current directory and `PATH`.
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
- Some missing APIs have fallbacks. Calls to the unimplemented imports
  listed in `build.py` print the API name and terminate with exit status 78.
- Startup uses the supplied executable path when handle-based path
  resolution is unavailable. Path combination is limited to `MAX_PATH`.
- The Windows 9x build converts supported filesystem and registry operations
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
