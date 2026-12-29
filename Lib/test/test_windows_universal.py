"""Windows runtime capabilities in both ordinary and consolidated builds."""
import os
import shutil
import sys
import tempfile
import time
import unittest

WINDOWS = sys.platform == 'win32'
WIN9X = WINDOWS and sys.getwindowsversion()[3] == 1
NT = WINDOWS and sys.getwindowsversion()[3] == 2


def queue_producer(queue, producer):
    for index in range(4):
        queue.put((producer, index, b'x' * 8192))


@unittest.skipUnless(WINDOWS, 'requires Windows')
class WindowsRuntimeTests(unittest.TestCase):

    def test_queue_producers(self):
        import multiprocessing
        queue = multiprocessing.Queue()
        children = [multiprocessing.Process(target=queue_producer, args=(queue, producer))
                    for producer in range(2)]
        try:
            for child in children:
                child.start()
            actual = [queue.get(timeout=10) for index in range(8)]
            expected = [(producer, index, b'x' * 8192)
                        for producer in range(2) for index in range(4)]
            self.assertEqual(sorted(actual), expected)
            for child in children:
                child.join(10)
                self.assertEqual(child.exitcode, 0)
        finally:
            for child in children:
                if child.pid is not None:
                    if child.is_alive():
                        child.terminate()
                    child.join(5)
            queue.close()
            queue.join_thread()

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
        releases = {(1, 4, 0): '95', (1, 4, 10): '98', (1, 4, 90): 'Me',
                    (2, 4, 0): 'NT', (2, 5, 0): '2000'}
        key = version[3], version[0], version[1]
        if key not in releases:
            self.skipTest('requires Windows 9x, NT 4, or 2000')
        self.assertEqual(platform.win32_ver()[:2],
                         (releases[key], '%d.%d.%d' % version[:3]))

    def test_stat_trailing_separator(self):
        directory = tempfile.mkdtemp()
        try:
            expected = os.stat(directory).st_mode
            for suffix in ('\\', '/'):
                self.assertEqual(os.stat(directory + suffix).st_mode, expected)
            self.assertRaises(WindowsError, os.stat, directory + '-missing\\')
        finally:
            os.rmdir(directory)

    def test_registry_delete_is_not_recursive(self):
        import _winreg
        root = _winreg.HKEY_CURRENT_USER
        path = r'Software\CPythonUniversalDelete-%d' % os.getpid()
        _winreg.CreateKey(root, path + r'\child').Close()
        try:
            self.assertRaises(WindowsError, _winreg.DeleteKey, root, path)
            _winreg.OpenKey(root, path + r'\child').Close()
        finally:
            for name in (path + r'\child', path):
                _winreg.DeleteKey(root, name)
        self.assertRaises(WindowsError, _winreg.OpenKey, root, path)

    def test_expand_environment_strings(self):
        import _winreg
        os.environ['PYTHON_UNIVERSAL_TEST'] = 'x' * 1500
        try:
            self.assertEqual(
                _winreg.ExpandEnvironmentStrings(u'%PYTHON_UNIVERSAL_TEST%\\end'),
                u'x' * 1500 + u'\\end')
        finally:
            del os.environ['PYTHON_UNIVERSAL_TEST']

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


@unittest.skipUnless(WIN9X, 'requires Windows 9x')
class Windows9xRuntimeTests(unittest.TestCase):
    def test_shared_mapped_file(self):
        import mmap
        directory = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, directory)
        stream = open(os.path.join(directory, 'mapped.dat'), 'w+b')
        self.addCleanup(stream.close)
        stream.write(b'a' * 4096)
        stream.flush()
        first = mmap.mmap(stream.fileno(), 4096)
        self.addCleanup(first.close)
        second = mmap.mmap(stream.fileno(), 4096)
        self.addCleanup(second.close)
        with self.assertRaises(WindowsError) as caught:
            first.resize(8192)
        self.assertEqual(caught.exception.winerror, 1224)
        self.assertEqual(first[:], b'a' * 4096)
        self.assertEqual(second[:], first[:])
        second.close()
        first.resize(8192)
        self.assertEqual(len(first), 8192)
        self.assertEqual(first[:4096], b'a' * 4096)

    @unittest.skipUnless('[gcc]' in sys.version, 'requires the DOS timestamp helper')
    def test_directory_timestamps(self):
        directory = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, directory)
        path = os.path.join(directory, 'directory')
        os.mkdir(path)
        for timestamp in (2222164800, 4115534400, 4294967294):
            os.utime(path, (timestamp, timestamp))
            self.assertEqual(os.stat(path).st_mtime, timestamp)
        original = os.stat(path).st_mtime
        with self.assertRaises(WindowsError) as caught:
            os.utime(path, (2**32, 2**32))
        self.assertEqual(caught.exception.winerror, 13)
        self.assertEqual(os.stat(path).st_mtime, original)

    def test_large_stream_buffers(self):
        import socket
        import threading
        listener = socket.socket()
        self.addCleanup(listener.close)
        listener.bind(('127.0.0.1', 0))
        listener.listen(1)
        client = socket.create_connection(listener.getsockname(), 30)
        self.addCleanup(client.close)
        server = listener.accept()[0]
        self.addCleanup(server.close)
        data = b'0123456789abcdef' * 65536
        thread = threading.Thread(target=client.sendall, args=(data,))
        thread.start()
        received = []
        remaining = len(data)
        while remaining:
            block = server.recv(remaining)
            self.assertTrue(block)
            received.append(block)
            remaining -= len(block)
        thread.join()
        self.assertEqual(b''.join(received), data)

    def test_registry_values_are_lossless(self):
        import _winreg
        path = r'Software\CPythonUniversal-%d' % os.getpid()
        key = _winreg.CreateKey(_winreg.HKEY_CURRENT_USER, path)
        self.addCleanup(_winreg.DeleteKey, _winreg.HKEY_CURRENT_USER, path)
        self.addCleanup(key.Close)
        for value_type, original, unsupported in (
            (_winreg.REG_SZ, u'cafe', u'\u2603'),
            (_winreg.REG_MULTI_SZ, [u'cafe'], [u'\u2603']),
        ):
            _winreg.SetValueEx(key, 'value', 0, value_type, original)
            with self.assertRaises(UnicodeError):
                _winreg.SetValueEx(key, 'value', 0, value_type, unsupported)
            self.assertEqual(_winreg.QueryValueEx(key, 'value'), (original, value_type))


def test_main():
    from test import test_support
    test_support.run_unittest(WindowsRuntimeTests, Windows9xRuntimeTests)


if __name__ == '__main__':
    unittest.main()
