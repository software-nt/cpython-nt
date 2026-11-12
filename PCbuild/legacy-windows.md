# Legacy Windows build limitations

The opt-in MinGW-w64 build targets x86_32 Windows with i686 instructions by default,
x87 floating point, and the system MSVCRT. It has been exercised on
Windows 95 OSR 2.1, Windows 98 SE, Windows NT 4 SP6, and Windows 2000 SP4.
Windows 95 needs a compatible system MSVCRT (Visual C Runtime),
TCP/IP support, and Microsoft's Winsock 2.
The regular Visual Studio build defaults to `v90`.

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
  resolution and access times have date-only resolution. Updating a
  directory's times with `os.utime` returned access denied on both 9x
  guests. Both guests also rejected regular-file timestamps from 1900
  and 1969.
  [Microsoft File Times](https://learn.microsoft.com/en-us/windows/win32/sysinfo/file-times)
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
- The optional `_msi` extension needs usable Windows Installer and
  Cabinet libraries. The Windows 98 guest passed its UUID probe.
  Neither library loaded in the tested Windows 95 guest.

## Build and extension constraints

- The MinGW build uses 32-bit `time_t` to match the older system CRT.
  This limits the range of timestamps that CRT-backed APIs can represent.
  On Windows, `os.stat`, `os.fstat`, and `os.utime` convert between Win32
  `FILETIME` and signed 64-bit Unix seconds independently of the CRT.
  The filesystem determines the usable range and resolution. All four
  legacy guests round-tripped regular-file modification times through
  2100. NT 4 and Windows 2000 also round-tripped a date in 1900.
- The legacy build gets `time.time()` from the Win32 clock and converts
  `time.gmtime()` and `datetime` UTC timestamps through Win32 calendar
  APIs. All four guests passed UTC conversions for dates in 1900 and
  2100. For dates outside the CRT's local-time range, `time.localtime`,
  `time.ctime`, `time.mktime`, and the local `datetime` conversions use
  the active Windows time-zone rules. The older systems supply a single
  set of transition rules for all years. A process `TZ` override is
  supported only within the CRT's range. When `tm_isdst` is unspecified,
  the fallback applies the standard-time offset to repeated or skipped
  local times.
- Windows 95 rejects dynamic loading of DLLs with a PE TLS directory.
  The build omits that directory for its C DLLs. An extension built
  the same way must also avoid dependencies on PE TLS variables and
  callbacks. Build extensions against this Python DLL and a compatible
  CRT. [MinGW-w64 loader investigation](https://sourceforge.net/p/mingw-w64/mailman/mingw-w64-public/thread/20260729200624.pewhq4wulhgsuc3c@pali/?page=1)
- The optional SQLite build uses the ANSI Windows backend and synchronous
  file I/O. It disables write-ahead logging and memory-mapped files.
  File-backed databases work on Windows 95 using a fallback for the
  Windows UTF-8 conversion APIs. Database filenames on 9x must
  round-trip through the system file code page. SQLite may report
  `MemoryError` when that conversion fails.
- `--ctypes` builds `_ctypes` and `_ctypes_test` with the bundled libffi.
  Windows 95 provides `GetErrorInfo` in OLEAUT32. The MinGW link order
  selects that import library first.
- The Windows 95 guest lacks CRYPT32. `_ssl` can use an explicit CA file
  and OpenSSL's default paths there. The Win95 OpenSSL patch is needed
  for reading certificate files because its Windows APIs lack CP_UTF8.
- File-backed Berkeley DB passed on all four guests. Its replication
  manager requires `SignalObjectAndWait`, which Windows 95 lacks.
- The GUI build was exercised with Tcl/Tk 8.4.20 and Tix 8.4.3. For
  Windows 9x and NT 4, use Tcl/Tk 8.4. The Tcl/Tk build used the vendor
  Windows source lists with `HAVE_NO_SEH` and local names for Tcl/Tk's
  exception-registration structures to avoid the current MinGW header
  typedef. Tk needs the Windows headers before X11's `ControlMask`
  definition and `OEMRESOURCE` for its bitmap constants.
  [Tcl on Windows](https://www.tcl-lang.org/faq/tclwin.htm)

## Validation scope

The legacy MinGW build has passed interpreter, C extension, and embedding
smoke tests in the four guests. `test_win9x`, `test_file`, `test_ntpath`,
`test_io`, and `test_os` passed on both 9x guests. Tests that depend on
optional ctypes are skipped when it is unavailable, and the directory
timestamp test skips the verified Windows 9x access denial.

The initial MinGW suite baseline ran 405 modules on each of the four
guests. Windows 95 completed after the test launcher was changed to
supervise Python children directly through Win32. The baseline identified
CRT math and locale differences, socket options unavailable in older
Winsock, and test cases that require native Unicode filenames. The
Japanese code page regression test needs a Windows 9x guest running
with code page 932. The tested guests use code page 1252.

Targeted follow-up tests passed locale, SSL, hashing, and Berkeley DB on
Windows 95 and 98. Both guests passed `test_tcl` and two consecutive
`test_subprocess` runs after the final fixes. Both also passed
`test_multiprocessing` with 175 cases and 20 skips each. Direct probes
verified a 16 MiB echo, live endpoint transfer through a queue, and
EOF while the child stayed alive. Four concurrent producers passed
through each queue type on both guests. Windows 95 passed after a reboot
following a fatal VMM exception during an earlier large-message echo.
All four guests exercised Tcl, Tk, Tix, the GUI launcher, and synchronous
`winsound` playback. The ctypes regression module passed on Windows 98,
NT 4, and Windows 2000. Windows 95 passed imports, cdecl and stdcall
calls, and callbacks. The full ctypes module reached its timeout in the
tests with 32 MiB type names.

The experimental `--arch i486` build selects system CRT math imports
to avoid i686 x87 instructions from the toolchain's static runtime.
Instruction inspection and guest smoke tests cannot establish behavior
on a physical 486. The interpreter, math, zlib, and Winsock smoke tests
passed on both 9x guests.

Native command-line builds of the core passed with Visual C++ 6 on
Windows 95, Windows 98, and NT 4, and with Visual C++ 2005 on Windows 2000.
The native interpreters ran zlib, float, and UTC date/time smoke tests.
Windows 95 lacks `InterlockedCompareExchange`, so the legacy VC6 build
uses an inline x86 compare-and-exchange. The Windows 95 run paired the
previously built VC6 launcher with the rebuilt core DLL. The builds used
the current core source list with `Py_LEGACY_WINDOWS`. The historical IDE
projects and optional modules need separate native build verification.
