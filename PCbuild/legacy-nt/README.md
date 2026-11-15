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
the package to a guest.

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
directory, and redirected streams. On Windows 9x it also checks strict
ANSI conversion for paths and child arguments and opens a registry key.
It prints the OS version and exits with status 0 on success.
The `_tkinter` smoke check uses a Windows desktop for widgets and an event
loop timer.

Build with `--test-modules` to add the native C API, Argument Clinic,
buffer, console, and extension-loading test modules and the
`_testembed.exe` test executable. The smoke test loads the `abi3` and
`abi3t` sample extensions and exercises their C functions and types.

## Current limits

- The package includes built-in `unicodedata` and `mmap`, the standard-library ZIP,
  and `_asyncio`, `_multiprocessing`, `_queue`, `_socket`, `_uuid`,
  `_zoneinfo`, `select`, `pyexpat`, `_elementtree`, and `winsound` as
  native extensions.
- The legacy build reuses a CryptoAPI provider for the operating system
  random number generator. Repeatedly reopening the provider can fail
  on Windows 98.
- The optional Tcl/Tk 8.5.19 build uses Tk's script implementations of the
  common dialogs on Windows 9x. Tcl's separately built DDE and registry
  packages and the Win16 helper for Tcl pipelines are outside this bundle.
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
  in this build.
- On the four legacy targets, `asyncio` uses the Windows selector event
  loop. It supports sockets. Async subprocesses and pipe transports
  still require the proactor loop. The included `_overlapped` extension
  and the proactor work when running the package on Windows 11.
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
- On old NT versions, pending overlapped I/O can be canceled only from the
  issuing thread. The legacy build uses `CancelIo` when `CancelIoEx` is absent.
- On systems without extended startup attributes, subprocesses can use
  redirected streams with `close_fds=False`. This can pass other inheritable
  handles to the child. Requests for a selective handle list, including
  redirection with the default `close_fds=True`, raise `NotImplementedError`.
  This affects subprocess cases in the SQLite, ctypes, UUID, and zoneinfo
  regression suites.
  Windows 9x also requires child arguments, paths, and environment values
  to round-trip through the ANSI code page.
- On Windows 9x, `os.dup()` fails for descriptors whose handles do not
  support clearing the inherit flag. This prevents the descriptor-count
  check in `test_socket.BasicTCPTest.testFromFdError` from running.
- On Windows 9x, `os.chmod()` can change the read-only attribute by path.
  Changes by file descriptor, including `os.fchmod()`, require handle-based
  attribute updates and raise Windows error 120 on these systems.
- Legacy file copies use `CopyFileExW` on NT and `CopyFileA` on Win9x
  when `CopyFile2` is unavailable. Win9x paths must round-trip through the
  ANSI code page.
- On NT 4, `os.link()` uses native NT file information to create hard links
  on NTFS. Windows 9x does not provide hard links.
- Where the volume path API is absent, Python determines the volume from the
  drive or UNC share root. Windows 2000 can enumerate volume GUIDs. It lacks
  the API for listing all mount paths for a GUID, so `os.listmounts()`
  raises Windows error 120. On NT 4 and Win9x, `os.listvolumes()` also raises
  this error. `os.listdrives()` works on all four targets.
- Where the long path API is absent, Python expands short names with
  directory queries. This fallback is limited to `MAX_PATH`.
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
  `os.add_dll_directory()` raises Windows error 120 when the OS lacks
  that API. Windows 9x also requires DLL paths to round-trip through the
  ANSI code page.
  `ctypes.util.dllist()` requires PSAPI, which is absent on the tested
  Windows 9x guests.
  The Clang/MinGW build does not translate structured exceptions raised
  by foreign functions into Python exceptions.
- Some missing APIs have fallbacks. Calls to the unimplemented imports
  listed in `build.py` print the API name and terminate with exit status 78.
  This covers paths such as several registry and volume operations.
- Startup uses the supplied executable path when handle-based path
  resolution is unavailable. Path combination is limited to `MAX_PATH`.
- The Windows 9x build converts supported filesystem and registry operations
  through the system ANSI code page. Paths that cannot round-trip through the
  code page raise an error. The MIME type reader also uses ANSI registry
  APIs. Windows 9x does not enforce directory ACLs,
  including those requested with `os.mkdir(..., 0o700)`.
- The native CP1252 table on the tested Windows 95 OSR2.1 installation
  decodes byte `0x80` as U+0080. It cannot encode the euro sign, so
  `test_codecs.CodePageTest.test_cp1252` fails there. Python's built-in
  `cp1252` codec maps the euro sign to `0x80`.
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
- The legacy build formats `%Y` with a minimum of four digits and provides
  `%C`, `%D`, `%e`, `%F`, `%h`, `%n`, `%R`, `%T`, `%t`, and `%u`.
  Locale-specific formatting still uses the legacy CRT.
