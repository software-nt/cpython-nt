"""Run with the packaged x86_32 Windows NT runtime from its directory."""

import asyncio
import importlib.util
import json
import math
import mmap
import multiprocessing
import os
import queue
import select
import socket
import subprocess
import sys
import tempfile
import threading
import time


def put_child(result):
    result.put((os.getpid(), 42))


async def async_check():
    await asyncio.sleep(0.01)
    return 42


def main():
    assert sys.platform == "win32" and sys.maxsize == 2**31 - 1
    assert sys.getwindowsversion().platform == 2
    assert "site" in sys.modules
    assert math.sqrt(1764) == 42
    assert compile(r"'\N{SNAKE}'", "<smoke>", "eval").co_consts[0] == "\U0001f40d"
    assert len(os.urandom(32)) == 32
    assert asyncio.run(async_check()) == 42

    start = time.perf_counter()
    time.sleep(0.03)
    assert time.perf_counter() - start >= 0.01
    assert time.get_clock_info("monotonic").monotonic

    with tempfile.TemporaryDirectory() as directory:
        path = os.path.join(directory, "\u65e5\u672c\u8a9e\u042f.txt")
        with open(path, "wb") as stream:
            stream.write(b"Windows NT")
        with open(path, "r+b") as stream:
            with mmap.mmap(stream.fileno(), 0) as view:
                assert view[:] == b"Windows NT"
            assert os.fstat(stream.fileno()).st_size == 10
        os.utime(path, (1700000000, 1700000000))
        assert os.stat(path).st_mtime == 1700000000
        os.rename(path, path + ".renamed")

        arguments = ["\u65e5\u672c\u8a9e\U0001f40d", "", "with space", 'quote"here']
        child = subprocess.run(
            [sys.executable, "-E", "-S", "-c",
             "import json,sys; print(json.dumps(sys.argv[1:]))", *arguments],
            capture_output=True, check=True, timeout=30)
        assert json.loads(child.stdout) == arguments
        child = subprocess.run(
            [sys.executable, "-E", "-S", "-c",
             "import sys; sys.stdout.buffer.write(sys.stdin.buffer.read())"],
            input=b"redirected", capture_output=True, check=True, timeout=30)
        assert child.stdout == b"redirected"

    results = queue.Queue()
    thread = threading.Thread(target=results.put, args=(42,))
    thread.start()
    thread.join(30)
    assert not thread.is_alive()
    assert results.get(timeout=30) == 42

    with socket.socket() as server:
        server.bind(("127.0.0.1", 0))
        server.listen()
        server.settimeout(30)
        with socket.create_connection(server.getsockname(), timeout=30) as client:
            connection, _ = server.accept()
            with connection:
                connection.settimeout(30)
                client.sendall(b"loopback")
                assert select.select([connection], [], [], 30)[0] == [connection]
                assert connection.recv(8) == b"loopback"

    context = multiprocessing.get_context("spawn")
    result = context.Queue()
    child = context.Process(target=put_child, args=(result,))
    try:
        child.start()
        pid, answer = result.get(timeout=30)
        child.join(30)
        assert child.exitcode == 0
        assert (pid, answer) == (child.pid, 42)
    finally:
        if child.is_alive():
            child.terminate()
            child.join(30)
        result.close()
        result.join_thread()

    for name in ("_asyncio", "_multiprocessing", "_queue", "_socket", "_uuid",
                 "_zoneinfo", "pyexpat", "_elementtree", "winsound"):
        assert importlib.util.find_spec(name) is not None, name
        __import__(name)
    print(sys.version)
    print(sys.getwindowsversion())
    print("Windows NT runtime smoke checks passed")


if __name__ == "__main__":
    main()
