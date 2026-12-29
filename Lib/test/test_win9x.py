"""Regression tests for legacy Windows compatibility."""

import io
import os
import shutil
import sys
import tempfile
import unittest


WIN9X = sys.platform == 'win32' and sys.getwindowsversion()[3] == 1


@unittest.skipUnless(WIN9X, 'requires Windows 9x')
class Win9xPathTests(unittest.TestCase):

    def setUp(self):
        directory = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, directory)
        self.directory = directory.decode('mbcs')

    def code_page_path(self, name):
        path = os.path.join(self.directory, name)
        if path.encode('mbcs').decode('mbcs') != path:
            self.skipTest('test filename must round-trip through mbcs')
        return path

    def test_unicode_path_round_trip(self):
        path = self.code_page_path(u'caf\xe9.txt')
        with io.open(path, 'wb') as f:
            self.assertEqual(f.name, path)
            f.write(b'test')
        fd = os.open(path, os.O_RDONLY | os.O_BINARY)
        try:
            self.assertEqual(os.read(fd, 4), b'test')
        finally:
            os.close(fd)
        self.assertEqual(os.stat(path).st_size, 4)
        self.assertEqual(os.listdir(self.directory), [u'caf\xe9.txt'])
        os.unlink(path)

    def test_lossy_path_is_rejected(self):
        path = os.path.join(self.directory, u'file\u2603')
        if path.encode('mbcs').decode('mbcs') == path:
            self.skipTest('test filename must be unrepresentable in mbcs')
        with self.assertRaises(UnicodeError):
            io.open(path, 'wb')
        with self.assertRaises(UnicodeError):
            os.open(path, os.O_CREAT | os.O_WRONLY)
        with self.assertRaises(UnicodeError):
            os.mkdir(path)
        self.assertEqual(os.listdir(self.directory), [])

    def test_dbcs_trailing_backslash_byte(self):
        name = u'\u8868'
        if name.encode('mbcs') != b'\x95\\':
            self.skipTest('requires the Windows Japanese ANSI code page')
        path = os.path.join(self.directory, name)
        os.mkdir(path)
        self.addCleanup(os.rmdir, path)
        filename = os.path.join(path, u'child.txt')
        with io.open(filename, 'wb') as child:
            child.write(b'test')
        self.addCleanup(os.unlink, filename)
        self.assertEqual(os.listdir(path), [u'child.txt'])
        self.assertEqual(os.listdir(path.encode('mbcs')), ['child.txt'])
        self.assertEqual(os.stat(filename).st_size, 4)

    def test_sqlite_file_backed_database(self):
        from test import test_support
        sqlite3 = test_support.import_module('sqlite3')
        path = self.code_page_path(u'caf\xe9.sqlite')
        utf8_path = path.encode('utf-8')
        value = u'caf\xe9 \u2603'
        db = sqlite3.connect(utf8_path)
        try:
            db.execute('CREATE TABLE test (value TEXT)')
            db.execute('INSERT INTO test VALUES (?)', (value,))
            db.commit()
        finally:
            db.close()
        db = sqlite3.connect(utf8_path)
        try:
            self.assertEqual(db.execute('SELECT value FROM test').fetchone(),
                             (value,))
        finally:
            db.close()
        self.assertTrue(os.path.isfile(path))


@unittest.skipUnless(WIN9X, 'requires Windows 9x')
class Win9xTimeTests(unittest.TestCase):
    def test_utc_after_2038(self):
        import datetime
        import time

        timestamp = 4107585600L
        self.assertEqual(time.gmtime(timestamp), (2100, 3, 1, 12, 0, 0, 0, 60, 0))
        self.assertEqual(datetime.datetime.utcfromtimestamp(timestamp + 0.25),
                         datetime.datetime(2100, 3, 1, 12, 0, 0, 250000))
        self.assertEqual(datetime.datetime.utcfromtimestamp(-0.25),
                         datetime.datetime(1969, 12, 31, 23, 59, 59, 750000))

    @unittest.skipIf('TZ' in os.environ, 'wide local conversion uses the Windows time zone')
    def test_local_time_outside_crt_range(self):
        import calendar
        import datetime
        import time

        for year, month in ((1900, 1), (2100, 1), (2100, 7)):
            timestamp = calendar.timegm((year, month, 15, 12, 0, 0))
            local = time.localtime(timestamp)
            self.assertEqual(time.mktime(local), timestamp)
            self.assertEqual(time.ctime(timestamp), time.asctime(local))
            expected = datetime.datetime(*local[:6])
            self.assertEqual(datetime.datetime.fromtimestamp(timestamp + 0.25),
                             expected.replace(microsecond=250000))
            self.assertEqual(datetime.date.fromtimestamp(timestamp), expected.date())


def test_main():
    from test import test_support
    test_support.run_unittest(Win9xPathTests, Win9xTimeTests)


if __name__ == '__main__':
    unittest.main()
