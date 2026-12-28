"""Runtime selection in builds that support both NT and Windows 9x."""

import importlib.util
import json
import os
import shutil
import socket
import subprocess
import sys
import tempfile
import unittest

from test.support import import_helper, os_helper

WIN9X = sys.platform == "win32" and sys.getwindowsversion().platform == 1


@unittest.skipUnless(sys.platform == "win32", "Windows-specific tests")
class UniversalWindowsTests(unittest.TestCase):
    def require_nt(self):
        if WIN9X:
            self.skipTest("requires Windows NT")

    def test_wide_command_line(self):
        self.require_nt()
        arguments = ["\u65e5\u672c\u8a9e\u042f\U0001f40d", "", "space here",
                     'quote"here', "trailing\\", 'slash\\\\"quote']
        result = subprocess.run(
            [sys.executable, "-E", "-S", "-c",
             "import sys,json;print(json.dumps(sys.argv[1:]))", *arguments],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True)
        self.assertEqual(json.loads(result.stdout), arguments)

    def test_unvirtualized_windows_version(self):
        self.require_nt()
        ctypes = import_helper.import_module("ctypes")
        ntdll = ctypes.WinDLL("ntdll.dll")
        if not hasattr(ntdll, "RtlGetVersion"):
            self.skipTest("RtlGetVersion is unavailable")
        version = ctypes.create_string_buffer(5 * 4 + 128 * 2)
        ctypes.c_ulong.from_buffer(version).value = len(version)
        self.assertEqual(ntdll.RtlGetVersion(version), 0)
        native = tuple(ctypes.c_ulong.from_buffer(version, offset).value
                       for offset in (4, 8, 12))
        self.assertEqual(sys.getwindowsversion()[:3], native)

    def test_unicode_filesystem(self):
        self.require_nt()
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "\u65e5\u672c\u8a9e\u042f\U0001f40d")
            os.mkdir(path)
            with os_helper.change_cwd(path):
                # GetTempPath may supply a short spelling on old NT.
                self.assertTrue(os.path.samefile(os.getcwd(), path))
                self.assertEqual(os.path.basename(os.getcwd()), os.path.basename(path))
                with open("\u4e2d.txt", "wb") as stream:
                    stream.write(b"universal")
                    self.assertFalse(os.get_inheritable(stream.fileno()))
                self.assertEqual(os.listdir(), ["\u4e2d.txt"])
                self.assertEqual(os.stat("\u4e2d.txt").st_size, 9)
                os.replace("\u4e2d.txt", "\u042f.txt")
                os.utime("\u042f.txt", (1700000000, 1700000000))
                self.assertEqual(os.stat("\u042f.txt").st_mtime, 1700000000)
                os.unlink("\u042f.txt")
            os.rmdir(path)

    def test_unicode_dll_path(self):
        self.require_nt()
        ctypes = import_helper.import_module("_ctypes")
        extension = import_helper.import_module("_ctypes_test")
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "\u65e5\u672c\u8a9e\u042f.pyd")
            shutil.copyfile(extension.__file__, path)
            handle = ctypes.LoadLibrary(path)
            try:
                self.assertNotEqual(handle, 0)
            finally:
                ctypes.FreeLibrary(handle)

    def test_modern_long_paths(self):
        self.require_nt()
        if sys.getwindowsversion().major < 10:
            self.skipTest("requires modern Windows long-path support")
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE,
                            r"SYSTEM\CurrentControlSet\Control\FileSystem") as key:
            try:
                enabled, _ = winreg.QueryValueEx(key, "LongPathsEnabled")
            except FileNotFoundError:
                enabled = False
        if not enabled:
            self.skipTest("LongPathsEnabled is not configured")
        with tempfile.TemporaryDirectory() as directory:
            first = os.path.join(directory, "a" * 128)
            second = os.path.join(first, "b" * 128)
            os.mkdir(first)
            os.mkdir(second)
            path = os.path.join(second, "data.txt")
            self.assertGreater(len(path), 260)
            with open(path, "wb") as stream:
                stream.write(b"long path")
            self.assertEqual(os.stat(path).st_size, 9)

    def test_nt_socket_option(self):
        self.require_nt()
        self.assertTrue(hasattr(socket, "SO_EXCLUSIVEADDRUSE"))
        with socket.socket() as sock:
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
            self.assertNotEqual(sock.getsockopt(socket.SOL_SOCKET,
                                              socket.SO_EXCLUSIVEADDRUSE), 0)

    def test_modern_networking(self):
        self.require_nt()
        if sys.getwindowsversion().major < 10:
            self.skipTest("requires modern NT networking")
        self.assertTrue(hasattr(socket, "AF_HYPERV"))
        interfaces = socket.if_nameindex()
        self.assertTrue(interfaces)
        index, name = interfaces[0]
        self.assertEqual(socket.if_nametoindex(name), index)
        self.assertEqual(socket.if_indextoname(index), name)
        with socket.socket(socket.AF_INET6, socket.SOCK_STREAM) as listener:
            self.assertTrue(socket.has_ipv6)
            listener.bind(("::1", 0))
            listener.listen()
            with socket.create_connection(listener.getsockname()[:2]) as client:
                peer, _ = listener.accept()
                with peer:
                    client.sendall(b"ipv6")
                    self.assertEqual(peer.recv(4), b"ipv6")
        packed = socket.inet_pton(socket.AF_INET6, "::1")
        self.assertEqual(socket.inet_ntop(socket.AF_INET6, packed), "::1")

    def test_socket_share_uses_windows_unicode_abi(self):
        with socket.socket() as original:
            data = original.share(os.getpid() & 0xffffffff)
            # WSAPROTOCOL_INFOW's fixed ABI includes 256 UTF-16 characters.
            self.assertEqual(len(data), 116 + 256 * 2)
            with socket.fromshare(data) as duplicate:
                self.assertEqual(duplicate.family, original.family)
                if not WIN9X:
                    self.assertFalse(duplicate.get_inheritable())

    def test_nt_wmi_module(self):
        self.require_nt()
        self.assertIsNotNone(importlib.util.find_spec("_wmi"))
        module = importlib.import_module("_wmi")
        if sys.getwindowsversion().major >= 6:
            self.assertIn("Caption=", module.exec_query(
                "SELECT Caption FROM Win32_OperatingSystem"))

    def test_zstd_workers(self):
        zstd = import_helper.import_module("compression.zstd")
        parameter = zstd.CompressionParameter.nb_workers
        if WIN9X or sys.getwindowsversion().major < 6:
            self.assertEqual(parameter.bounds(), (0, 0))
            with self.assertRaises(ValueError):
                zstd.ZstdCompressor(options={parameter: 1})
        else:
            self.assertGreaterEqual(parameter.bounds()[1], 1)
            data = bytes(range(256)) * 8192
            compressor = zstd.ZstdCompressor(options={parameter: 1})
            compressed = compressor.compress(data) + compressor.flush()
            self.assertEqual(zstd.decompress(compressed), data)

    def test_performance_query(self):
        import _winapi
        try:
            info = _winapi.GetPerformanceInfo()
        except OSError as error:
            if not WIN9X and sys.getwindowsversion()[:2] >= (5, 1):
                raise
            self.assertEqual(error.winerror, 120)  # ERROR_CALL_NOT_IMPLEMENTED
        else:
            self.assertGreater(info["PageSize"], 0)
            self.assertGreater(info["PhysicalTotal"], 0)

    def test_sqlite_kernel_capabilities(self):
        if importlib.util.find_spec("_sqlite3") is None:
            self.skipTest("_sqlite3 was not built")
        # An existing extension that fails to load is a regression.
        sqlite3 = importlib.import_module("sqlite3")
        with tempfile.TemporaryDirectory() as directory:
            path = os.path.join(directory, "capabilities.db")
            connection = sqlite3.connect(path)
            try:
                mode, = connection.execute("PRAGMA journal_mode=wal").fetchone()
                self.assertEqual(mode, "delete" if WIN9X else "wal")
                connection.execute("PRAGMA mmap_size=1048576")
                connection.execute("CREATE TABLE data (value BLOB)")
                values = [(bytes([index]) * 8192,) for index in range(32)]
                connection.executemany("INSERT INTO data VALUES (?)", values)
                connection.commit()
                self.assertEqual(connection.execute("PRAGMA integrity_check").fetchone(),
                                 ("ok",))
                self.assertEqual(connection.execute("SELECT value FROM data").fetchall(),
                                 values)
            finally:
                connection.close()


@unittest.skipUnless(WIN9X, "requires Windows 9x")
class Windows9xRuntimeTests(unittest.TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.fname = os.path.join(directory.name, "file.txt")
        self.dirname = os.path.join(directory.name, "directory")
        with open(self.fname, "wb"):
            pass
        os.mkdir(self.dirname)

    def test_win9x_large_time(self):
        # Dates past 2038, after February 2100, and at the end of VFAT's range.
        for mtime in (2_222_164_800, 4_115_534_400, 4_294_967_294):
            with self.subTest(mtime=mtime):
                mtime_ns = mtime * 10**9
                os.utime(self.fname, (mtime, mtime))
                os.utime(self.dirname, ns=(mtime_ns, mtime_ns))
                self.assertEqual(os.stat(self.fname).st_mtime_ns, mtime_ns)
                self.assertEqual(os.stat(self.dirname).st_mtime_ns, mtime_ns)
                with open(self.fname, 'rb') as stream:
                    self.assertEqual(os.fstat(stream.fileno()).st_mtime_ns, mtime_ns)

        for path in (self.fname, self.dirname):
            original = os.stat(path).st_mtime_ns
            with self.subTest(path=path):
                with self.assertRaises(OSError) as caught:
                    os.utime(path, (2**32, 2**32))
                self.assertEqual(caught.exception.winerror, 13)
                self.assertEqual(os.stat(path).st_mtime_ns, original)

    def test_dup_win9x_text_and_append(self):
        path = self.fname
        with open(path, "wb") as stream:
            stream.write(b'a\r\n')
        fd = os.open(path, os.O_RDWR | os.O_APPEND | os.O_TEXT)
        self.addCleanup(os.close, fd)
        copied = os.dup(fd)
        self.addCleanup(os.close, copied)
        self.assertEqual(os.read(copied, 3), b'a\n')
        self.assertEqual(os.lseek(fd, 0, os.SEEK_CUR), 3)
        os.lseek(copied, 0, os.SEEK_SET)
        self.assertEqual(os.write(copied, b'b\n'), 2)
        with open(path, 'rb') as f:
            self.assertEqual(f.read(), b'a\r\nb\r\n')


    def test_registry_ansi_values(self):
        import winreg

        path = rf"Software\CPythonWin9xRuntime-{os.getpid()}"
        with winreg.CreateKey(winreg.HKEY_CURRENT_USER, path) as key:
            self.addCleanup(winreg.DeleteKey, winreg.HKEY_CURRENT_USER, path)
            value = "caf\xe9"
            if value.encode("mbcs", "replace").decode("mbcs") != value:
                value = "cafe"
            winreg.SetValueEx(key, "value", 0, winreg.REG_SZ, value)
            self.assertEqual(winreg.QueryValueEx(key, "value"), (value, winreg.REG_SZ))
            with self.assertRaises(OSError):
                winreg.SetValueEx(key, "value", 0, winreg.REG_SZ, "\U0001f40d")
            self.assertEqual(winreg.QueryValueEx(key, "value"), (value, winreg.REG_SZ))

    def test_replace_preserves_existing_files(self):
        destination = os.path.join(self.dirname, "destination.txt")
        with open(self.fname, "wb") as stream:
            stream.write(b"source")
        with open(destination, "wb") as stream:
            stream.write(b"destination")
        with self.assertRaises(FileExistsError):
            os.replace(self.fname, destination)
        with open(self.fname, "rb") as stream:
            self.assertEqual(stream.read(), b"source")
        with open(destination, "rb") as stream:
            self.assertEqual(stream.read(), b"destination")


if __name__ == "__main__":
    unittest.main()
