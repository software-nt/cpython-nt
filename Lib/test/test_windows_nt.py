"""Runtime API selection on Windows NT 4, NT 5, NT 6, and newer."""

import importlib.util
import json
import os
import socket
import subprocess
import sys
import tempfile
import textwrap
import unittest

from test.support import import_helper, os_helper


@unittest.skipUnless(sys.platform == "win32" and sys.getwindowsversion().platform == 2,
                     "requires Windows NT")
class WindowsNTRuntimeTests(unittest.TestCase):
    def test_selector_fallback_without_overlapped(self):
        code = textwrap.dedent('''
            import collections
            import sys

            version = collections.namedtuple(
                'WindowsVersion', 'major minor build platform service_pack')
            sys.getwindowsversion = lambda: version(5, 0, 2195, 2, '')
            sys.modules['_overlapped'] = None

            import asyncio
            from asyncio import windows_events

            assert asyncio.EventLoop is windows_events.SelectorEventLoop
            async def answer():
                await asyncio.sleep(0)
                return 42
            assert asyncio.run(answer()) == 42
            for factory in (windows_events.ProactorEventLoop,
                            windows_events.IocpProactor):
                try:
                    factory()
                except NotImplementedError:
                    pass
                else:
                    raise AssertionError('proactor accepted unavailable APIs')
        ''')
        result = subprocess.run([sys.executable, '-E', '-S', '-c', code],
                                capture_output=True, timeout=30)
        self.assertEqual(result.returncode, 0, result.stderr.decode('ascii', 'backslashreplace'))

    def test_wide_command_line(self):
        arguments = ["\u65e5\u672c\u8a9e\u042f\U0001f40d", "", "space here",
                     'quote"here', "trailing\\", 'slash\\\\"quote']
        result = subprocess.run(
            [sys.executable, "-E", "-S", "-c",
             "import sys,json;print(json.dumps(sys.argv[1:]))", *arguments],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, check=True)
        self.assertEqual(json.loads(result.stdout), arguments)

    def test_unvirtualized_windows_version(self):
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

    def test_modern_long_paths(self):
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
        self.assertTrue(hasattr(socket, "SO_EXCLUSIVEADDRUSE"))
        with socket.socket() as sock:
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
            self.assertNotEqual(sock.getsockopt(socket.SOL_SOCKET,
                                              socket.SO_EXCLUSIVEADDRUSE), 0)

    def test_modern_networking(self):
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
                self.assertFalse(duplicate.get_inheritable())

    def test_nt_wmi_module(self):
        module = import_helper.import_module("_wmi")
        if sys.getwindowsversion().major >= 6:
            self.assertIn("Caption=", module.exec_query(
                "SELECT Caption FROM Win32_OperatingSystem"))

    def test_performance_query(self):
        import _winapi
        try:
            info = _winapi.GetPerformanceInfo()
        except OSError as error:
            if sys.getwindowsversion()[:2] >= (5, 1):
                raise
            self.assertEqual(error.winerror, 120)  # ERROR_CALL_NOT_IMPLEMENTED
        else:
            self.assertGreater(info["PageSize"], 0)
            self.assertGreater(info["PhysicalTotal"], 0)

