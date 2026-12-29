"""Smoke-test the core Python 2 runtime on NT and Windows 95/98."""
from __future__ import print_function

import os
import shutil
import sys
import tempfile


def echo(connection):
    try:
        connection.send_bytes(connection.recv_bytes())
    finally:
        connection.close()


def main():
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


if __name__ == '__main__':
    main()
