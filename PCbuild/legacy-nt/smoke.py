"""Smoke-test the Windows core; --optional also checks dependencies and GUI."""
from __future__ import print_function

import argparse
import os
import shutil
import sys
import tempfile


def echo(connection):
    try:
        connection.send_bytes(connection.recv_bytes())
    finally:
        connection.close()


def main(optional=False):
    import hashlib
    import multiprocessing
    import socket
    import subprocess
    import threading
    import time
    import zlib

    print(sys.version)
    print(sys.getwindowsversion())
    data = b'Python 2 NT runtime' * 1024
    assert zlib.decompress(zlib.compress(data)) == data
    assert len(hashlib.sha256(data).digest()) == 32
    assert len(os.urandom(32)) == 32

    listener = socket.socket()
    listener.bind(('127.0.0.1', 0))
    listener.listen(1)
    client = socket.create_connection(listener.getsockname(), 5)
    peer, _ = listener.accept()
    try:
        client.sendall(b'network')
        assert peer.recv(7) == b'network'
    finally:
        peer.close()
        client.close()
        listener.close()

    values = []
    thread = threading.Thread(target=lambda: values.append(42))
    thread.start()
    thread.join(5)
    assert values == [42]
    parent, child = multiprocessing.Pipe()
    process = multiprocessing.Process(target=echo, args=(child,))
    process.start()
    child.close()
    try:
        parent.send_bytes(data)
        assert parent.poll(10)
        assert parent.recv_bytes() == data
        process.join(10)
        assert process.exitcode == 0
    finally:
        if process.is_alive():
            process.terminate()
            process.join()
        parent.close()

    win9x = sys.getwindowsversion()[3] == 1
    directory = tempfile.mkdtemp()
    if not win9x:
        directory = directory.decode('mbcs')
    try:
        name = 'smoke.txt' if win9x else u'\u96ea\u2603.txt'
        filename = os.path.join(directory, name)
        with open(filename, 'wb') as stream:
            stream.write(data)
        with open(filename, 'rb') as stream:
            assert stream.read() == data
            assert os.fstat(stream.fileno()).st_size == len(data)
        os.utime(filename, (4102488000, 4102488000))
        assert os.stat(filename).st_mtime == 4102488000
        with open(filename, 'rb') as stream:
            assert os.fstat(stream.fileno()).st_mtime == 4102488000
    finally:
        shutil.rmtree(directory)

    start = time.clock()
    time.sleep(0.15)
    assert 0.05 < time.clock() - start < 5.0
    assert subprocess.check_output([sys.executable, '-E', '-B', '-c',
                                    "print('child process')"]).strip() == b'child process'
    print('Python 2 core, files, threads, sockets and IPC smoke passed')
    if optional:
        check_optional(data)


def check_optional(data):
    import bz2
    import ctypes
    import sqlite3
    import ssl

    assert bz2.decompress(bz2.compress(data)) == data
    assert ssl.SSLContext(ssl.PROTOCOL_TLSv1_2)
    callback = ctypes.CFUNCTYPE(ctypes.c_int, ctypes.c_int)(lambda value: value + 1)
    assert callback(41) == 42

    directory = tempfile.mkdtemp()
    try:
        database = sqlite3.connect(os.path.join(directory, 'smoke.db'))
        try:
            database.execute('CREATE TABLE data (value TEXT)')
            database.execute('INSERT INTO data VALUES (?)', (u'\u2603',))
            database.commit()
            assert database.execute('SELECT value FROM data').fetchone() == (u'\u2603',)
        finally:
            database.close()
        import bsddb
        database = bsddb.btopen(os.path.join(directory, 'smoke.bdb'), 'c')
        try:
            database[b'key'] = b'value'
            assert database[b'key'] == b'value'
        finally:
            database.close()

        import Tkinter
        import Tix
        import ttk
        root = Tkinter.Tk()
        root.withdraw()
        try:
            assert root.tk.call('info', 'patchlevel') == '8.5.19'
            assert root.tk.call('package', 'require', 'Tix') == '8.4.3'
            button = ttk.Button(root, text=u'\u2603')
            button.pack()
            box = Tix.ButtonBox(root)
            box.add('ok', text='OK')
            box.pack()
            completed = []
            root.after(10, lambda: completed.append(True))
            root.after(50, root.quit)
            root.mainloop()
            assert completed
        finally:
            root.destroy()
    finally:
        shutil.rmtree(directory)
    print('Python 2 optional modules and Tcl/Tk smoke passed')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--optional', action='store_true',
                        help='also check all optional dependencies and the GUI')
    main(parser.parse_args().optional)
