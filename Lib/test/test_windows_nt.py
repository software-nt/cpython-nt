"""Runtime capabilities of the Windows NT build."""
import os
import shutil
import sys
import tempfile
import time
import unittest


NT = sys.platform == 'win32' and sys.getwindowsversion()[3] == 2


@unittest.skipUnless(NT, 'requires Windows NT')
class WindowsRuntimeTests(unittest.TestCase):

    @unittest.skipUnless('[gcc]' in sys.version, 'requires the MSVCRT compatibility build')
    def test_wide_utc_dates(self):
        import datetime
        for seconds, date in ((-2208988800, (1900, 1, 1)),
                              (4102444800, (2100, 1, 1))):
            self.assertEqual(time.gmtime(seconds)[:3], date)
            self.assertEqual(datetime.datetime.utcfromtimestamp(seconds),
                             datetime.datetime(*date))

    @unittest.skipUnless('[gcc]' in sys.version, 'requires the MSVCRT compatibility build')
    def test_wide_local_dates(self):
        if 'TZ' in os.environ:
            self.skipTest('CRT TZ overrides do not define wide-date rules')
        for seconds in (-2208945600, 4102488000):
            self.assertEqual(time.mktime(time.localtime(seconds)), seconds)

    def ctypes(self):
        try:
            import ctypes
        except ImportError:
            self.skipTest('requires ctypes')
        return ctypes

    @unittest.skipUnless(NT, 'requires Windows NT')
    def test_native_windows_version(self):
        ctypes = self.ctypes()
        query = getattr(ctypes.WinDLL('ntdll.dll'), 'RtlGetVersion', None)
        if query is None:
            self.skipTest('RtlGetVersion is unavailable')
        version = ctypes.create_string_buffer(284)
        ctypes.c_ulong.from_buffer(version).value = len(version)
        self.assertEqual(query(version), 0)
        native = tuple(ctypes.c_ulong.from_buffer(version, offset).value
                       for offset in (4, 8, 12))
        self.assertEqual(sys.getwindowsversion()[:3], native)
        original = ctypes.create_string_buffer(156)
        ctypes.c_ulong.from_buffer(original).value = len(original)
        self.assertTrue(ctypes.WinDLL('kernel32.dll').GetVersionExA(original))
        reported = tuple(ctypes.c_ulong.from_buffer(original, offset).value
                         for offset in (4, 8))
        if reported == native[:2]:
            service_pack = original.raw[20:148].split('\0', 1)[0]
            self.assertEqual(sys.getwindowsversion().service_pack, service_pack)

    def test_legacy_platform_release(self):
        import platform
        version = sys.getwindowsversion()
        releases = {(2, 4, 0): 'NT', (2, 5, 0): '2000'}
        key = version[3], version[0], version[1]
        if key not in releases:
            self.skipTest('requires NT 4 or 2000')
        self.assertEqual(platform.win32_ver()[:2],
                         (releases[key], '%d.%d.%d' % version[:3]))

    def test_platform_information(self):
        import platform
        self.assertEqual(platform.win32_ver()[1],
                         '%d.%d.%d' % sys.getwindowsversion()[:3])
        self.assertTrue(platform.platform())

    def test_stat_trailing_separator(self):
        directory = tempfile.mkdtemp()
        try:
            expected = os.stat(directory).st_mode
            for suffix in ('\\', '/'):
                self.assertEqual(os.stat(directory + suffix).st_mode, expected)
            self.assertRaises(WindowsError, os.stat, directory + '-missing\\')
        finally:
            os.rmdir(directory)

    def test_elapsed_clock(self):
        start = time.clock()
        time.sleep(0.15)
        elapsed = time.clock() - start
        self.assertGreater(elapsed, 0.05)
        self.assertLess(elapsed, 5.0)

    def test_precise_wall_clock(self):
        ctypes = self.ctypes()
        if not hasattr(ctypes.WinDLL('kernel32.dll'), 'GetSystemTimePreciseAsFileTime'):
            self.skipTest('precise system clock is unavailable')
        samples = [time.time() for index in range(1000)]
        self.assertTrue(any(abs(value * 1000 - round(value * 1000)) > 0.01
                            for value in samples))

    def test_socket_capabilities(self):
        import socket
        try:
            socket.socket(socket.AF_INET6).close()
        except socket.error:
            available = False
        else:
            available = True
        if '[gcc]' in sys.version:
            self.assertEqual(socket.has_ipv6, available)
            self.assertEqual(hasattr(socket, 'AI_ADDRCONFIG'),
                             NT and sys.getwindowsversion()[0] >= 6)
        flags = getattr(socket, 'AI_ADDRCONFIG', 0)
        self.assertTrue(socket.getaddrinfo('127.0.0.1', 80, 0, socket.SOCK_STREAM, 0, flags))

    @unittest.skipUnless(NT, 'requires Windows NT')
    def test_unicode_filesystem(self):
        import io
        directory = tempfile.mkdtemp().decode('mbcs')
        self.addCleanup(shutil.rmtree, directory)
        path = os.path.join(directory, u'\u96ea\u2603')
        os.mkdir(path)
        filename = os.path.join(path, u'\u042f.txt')
        with io.open(filename, 'wb') as stream:
            stream.write(b'universal')
        self.assertEqual(os.listdir(path), [u'\u042f.txt'])
        self.assertEqual(os.stat(filename).st_size, 9)
        os.utime(filename, (1700000000, 1700000000))
        self.assertEqual(os.stat(filename).st_mtime, 1700000000)


def test_main():
    from test import test_support
    test_support.run_unittest(WindowsRuntimeTests)


if __name__ == '__main__':
    unittest.main()
