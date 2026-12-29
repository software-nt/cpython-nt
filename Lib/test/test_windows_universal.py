"""Windows runtime capabilities in both ordinary and consolidated builds."""
import os
import shutil
import subprocess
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


def remove_after_process(directory):
    # Older NT can briefly retain the child's mapped DLL after it exits.
    for attempt in range(40):
        try:
            shutil.rmtree(directory)
            return
        except WindowsError:
            if attempt == 39:
                raise
            time.sleep(0.05)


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

    @unittest.skipUnless(NT, 'requires Windows NT')
    def test_unicode_dll_filename(self):
        ctypes = self.ctypes()
        import _ctypes
        import _ctypes_test
        directory = tempfile.mkdtemp().decode('mbcs')
        self.addCleanup(shutil.rmtree, directory)
        filename = os.path.join(directory, u'\u96ea\u2603.pyd')
        shutil.copyfile(_ctypes_test.__file__, filename)
        handle = _ctypes.LoadLibrary(filename)
        self.addCleanup(_ctypes.FreeLibrary, handle)
        function = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.POINTER(ctypes.c_int))(
            ('_testfunc_deref_pointer', ctypes.CDLL(None, handle=handle)))
        self.assertEqual(function(ctypes.byref(ctypes.c_int(123))), 123)

    def test_extension_dependency_on_path(self):
        # Rename a DLL import to avoid needing a compiler for this check.
        # The altered search order skips the interpreter's own directory.
        package = os.path.dirname(sys.executable)
        source = os.path.join(package, '_tkinter.pyd')
        libraries = {'tcl85.dll': 'tclxx.dll', 'tk85.dll': 'tk85.dll'}
        if not all(os.path.isfile(name) for name in
                   [source] + [os.path.join(package, name) for name in libraries]):
            self.skipTest('requires the packaged Tcl/Tk extension')
        directory = tempfile.mkdtemp()
        self.addCleanup(remove_after_process, directory)
        for name in ('extension', 'dependency'):
            os.mkdir(os.path.join(directory, name))
        with open(source, 'rb') as stream:
            data = stream.read()
        self.assertEqual(data.count(b'tcl85.dll\0'), 1)
        with open(os.path.join(directory, 'extension', '_tkinter.pyd'), 'wb') as stream:
            stream.write(data.replace(b'tcl85.dll\0', b'tclxx.dll\0'))
        for name, copy in libraries.items():
            shutil.copyfile(os.path.join(package, name),
                            os.path.join(directory, 'dependency', copy))
        env = os.environ.copy()
        env['PATH'] = os.path.join(directory, 'dependency') + os.pathsep + env.get('PATH', '')
        code = "import imp;imp.load_dynamic('_tkinter',r'extension\_tkinter.pyd')"
        subprocess.check_call([sys.executable, '-E', '-s', '-B', '-S', '-c', code],
                              cwd=directory, env=env)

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

    def test_relative_extension_path(self):
        self.ctypes()
        import _ctypes_test
        directory = tempfile.mkdtemp()
        self.addCleanup(remove_after_process, directory)
        os.mkdir(os.path.join(directory, 'extension'))
        shutil.copyfile(_ctypes_test.__file__,
                        os.path.join(directory, 'extension', '_ctypes_test.pyd'))
        code = "import imp;imp.load_dynamic('_ctypes_test',r'extension\\_ctypes_test.pyd')"
        subprocess.check_call([sys.executable, '-E', '-s', '-B', '-S', '-c', code], cwd=directory)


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


@unittest.skipUnless(WINDOWS, 'requires Windows')
class SQLiteRuntimeTests(unittest.TestCase):
    def setUp(self):
        try:
            import sqlite3
        except ImportError:
            self.skipTest('requires sqlite3')
        self.sqlite3 = sqlite3
        directory = tempfile.mkdtemp()
        # Win9x cannot remove arbitrary Unicode paths through the CRT.
        self.directory = directory if WIN9X else directory.decode('mbcs')
        self.addCleanup(shutil.rmtree, self.directory)
        self.filename = os.path.join(self.directory, 'runtime.sqlite')

    def connect(self, filename=None):
        connection = self.sqlite3.connect(filename or self.filename)
        self.addCleanup(connection.close)
        return connection

    @unittest.skipUnless(NT, 'requires the Windows NT Unicode filesystem')
    def test_unicode_database_filename(self):
        filename = os.path.join(self.directory, u'\u96ea\u2603.sqlite')
        database = self.connect(filename)
        database.execute('CREATE TABLE data (value TEXT)')
        database.execute('INSERT INTO data VALUES (?)', (u'\u96ea\u2603',))
        database.commit()
        database.close()
        self.assertTrue(os.path.isfile(filename))
        database = self.connect(filename)
        self.assertEqual(database.execute('SELECT value FROM data').fetchone(),
                         (u'\u96ea\u2603',))

    @unittest.skipUnless(NT, 'requires Windows NT shared-memory locks')
    def test_wal_reader_and_writer(self):
        writer = self.connect()
        self.assertEqual(writer.execute('PRAGMA journal_mode=WAL').fetchone()[0], 'wal')
        writer.execute('CREATE TABLE data (value INTEGER)')
        writer.execute('INSERT INTO data VALUES (1)')
        writer.commit()
        reader = self.connect()
        reader.execute('BEGIN')
        self.assertEqual(reader.execute('SELECT COUNT(*) FROM data').fetchone()[0], 1)
        writer.execute('INSERT INTO data VALUES (2)')
        writer.commit()
        self.assertEqual(reader.execute('SELECT COUNT(*) FROM data').fetchone()[0], 1)
        reader.commit()
        self.assertEqual(reader.execute('SELECT COUNT(*) FROM data').fetchone()[0], 2)

    @unittest.skipUnless(NT, 'requires the Windows NT file mapping backend')
    def test_mapped_database_read(self):
        database = self.connect()
        self.assertGreater(database.execute('PRAGMA mmap_size=1048576').fetchone()[0], 0)
        database.execute('CREATE TABLE data (value BLOB)')
        database.executemany('INSERT INTO data VALUES (?)', [('x' * 4096,)] * 16)
        database.commit()
        self.assertEqual(database.execute('SELECT SUM(length(value)) FROM data').fetchone()[0],
                         16 * 4096)

    @unittest.skipUnless(WIN9X, 'requires Windows 9x')
    def test_unsupported_advanced_modes(self):
        database = self.connect()
        self.assertNotEqual(database.execute('PRAGMA journal_mode=WAL').fetchone()[0], 'wal')
        row = database.execute('PRAGMA mmap_size=1048576').fetchone()
        self.assertTrue(row is None or row[0] == 0)
        database.execute('CREATE TABLE data (value BLOB)')
        database.executemany('INSERT INTO data VALUES (?)', [('x' * 4096,)] * 16)
        database.commit()
        self.assertEqual(database.execute('SELECT SUM(length(value)) FROM data').fetchone()[0],
                         16 * 4096)


def test_main():
    from test import test_support
    test_support.run_unittest(WindowsRuntimeTests, Windows9xRuntimeTests,
                             SQLiteRuntimeTests)


if __name__ == '__main__':
    unittest.main()
