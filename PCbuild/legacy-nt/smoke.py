"""Run with the packaged legacy Python from its directory."""

import _elementtree
import _queue
import calendar
import contextlib
import faulthandler
import importlib.util
import json
import math
import mimetypes
import mmap
import msvcrt
import multiprocessing
import os
import pyexpat
import select
import shutil
import socket
import stat
import struct
import subprocess
import sys
import tempfile
import threading
import time
import winsound
from xml.etree import ElementTree


def put_child(result):
    result.put((os.getpid(), 42))


async def async_check():
    import asyncio
    await asyncio.sleep(0.01)
    return 42


def main():
    assert sys.platform == "win32"
    assert struct.calcsize("P") == 4
    assert "site" in sys.modules
    assert math.sqrt(1764) == 42
    assert json.loads('{"answer": 42}')["answer"] == 42
    assert compile(r"'\N{SNAKE}'", "<smoke>", "eval").co_consts[0] == "\U0001f40d"
    assert os.path.normcase("DIR/FILE.TXT") == "dir\\file.txt"
    assert mimetypes.guess_file_type("smoke.txt")[0] == "text/plain"
    assert callable(winsound.PlaySound)
    error_mode = msvcrt.GetErrorMode()
    assert msvcrt.SetErrorMode(error_mode) == error_mode
    msvcrt.ungetwch("\u0141")
    assert msvcrt.getwch() == "\u0141"
    if not faulthandler.is_enabled():
        faulthandler.enable()
        assert faulthandler.is_enabled()
    with tempfile.TemporaryFile() as stream:
        faulthandler.dump_traceback(file=stream, all_threads=True)
        stream.seek(0)
        assert b"Current thread 0x" in stream.read()
        faulthandler.disable()

    queue = _queue.SimpleQueue()
    queue.put(42)
    assert queue.get(block=False) == 42
    assert callable(select.select)
    tags = []
    parser = pyexpat.ParserCreate()
    parser.StartElementHandler = lambda tag, attributes: tags.append(tag)
    parser.Parse("<root><child/></root>", True)
    assert tags == ["root", "child"]
    assert ElementTree.Element is _elementtree.Element
    assert ElementTree.fromstring("<root/>").tag == "root"

    if importlib.util.find_spec("xxlimited_35") is not None:
        import xxlimited
        import xxlimited_35

        for module in xxlimited_35, xxlimited:
            assert module.foo(21, 21) == 42
            instance = module.new()
            instance.answer = 42
            assert instance.answer == 42

    if importlib.util.find_spec("_uuid") is not None:
        import _uuid
        import uuid

        assert uuid.UUID is _uuid.UUID
        assert uuid.uuid1().version == 1
        assert uuid.uuid4().version == 4
        assert uuid.uuid7().version == 7
        assert uuid.UUID(bytes_le=_uuid.UuidCreate()).version == 1

    if importlib.util.find_spec("_zoneinfo") is not None:
        import _zoneinfo
        from datetime import datetime, timedelta
        from io import BytesIO
        from zoneinfo import ZoneInfo

        assert ZoneInfo is _zoneinfo.ZoneInfo
        # A TZif v1 file with one fixed-offset local time type and no transitions.
        tzif = struct.pack(">4sc15x6I", b"TZif", b"\0", 0, 0, 0, 0, 1, 4)
        tzif += struct.pack(">lBB4s", 0, 0, 0, b"UTC\0")
        zone = ZoneInfo.from_file(BytesIO(tzif), key="Etc/UTC")
        assert datetime(2070, 1, 1, tzinfo=zone).utcoffset() == timedelta(0)
        assert zone.tzname(None) == "UTC"

    if importlib.util.find_spec("_asyncio") is not None:
        import _asyncio
        import asyncio

        assert asyncio.Future is _asyncio.Future

        async def echo(reader, writer):
            try:
                writer.write(await reader.readexactly(5))
                await writer.drain()
            finally:
                writer.close()
                await writer.wait_closed()

        async def check_asyncio():
            server = await asyncio.start_server(echo, "127.0.0.1", 0)
            async with server:
                reader, writer = await asyncio.open_connection(*server.sockets[0].getsockname())
                try:
                    writer.write(b"hello")
                    await writer.drain()
                    assert await reader.readexactly(5) == b"hello"
                    assert await reader.read() == b""
                finally:
                    writer.close()
                    await writer.wait_closed()

        asyncio.run(asyncio.wait_for(check_asyncio(), 10))

    if importlib.util.find_spec("_multiprocessing") is not None:
        import multiprocessing

        assert multiprocessing.cpu_count() >= 1
        ctx = multiprocessing.get_context("spawn")
        with ctx.Lock():
            reader, writer = ctx.Pipe(duplex=False)
            with reader, writer:
                assert not reader.poll(0)
                writer.send_bytes(b"multiprocessing")
                assert reader.poll(1)
                assert reader.recv_bytes() == b"multiprocessing"

    if importlib.util.find_spec("_tkinter") is not None:
        import tkinter
        from tkinter import ttk

        interpreter = tkinter.Tcl()
        assert interpreter.call("expr", "2**128") == 2**128
        assert interpreter.call("format", "%s", -2147483648) == "-2147483648"
        assert interpreter.call("set", "text", "caf\u00e9 \U0001f40d") == "caf\u00e9 \U0001f40d"
        root = tkinter.Tk()
        try:
            root.withdraw()
            label = tkinter.Label(root, text="CPython")
            label.pack()
            button = ttk.Button(root, text="OK")
            button.pack()
            root.update_idletasks()
            assert label.cget("text") == "CPython"
            assert button.cget("text") == "OK"
            text = tkinter.Text(root)
            text.insert("1.0", "\u00e9\u03bb\nx")
            indices = ("1.0", "1.1", "1.2", "2.0", "2.1")
            assert tuple(map(str, text.search_all("", "1.0", "end"))) == indices
            matches = text.search_all("", "end", "1.0", backwards=True)
            assert tuple(map(str, matches)) == indices[::-1]
            style = ttk.Style(root)
            if "winnative" in style.theme_names():
                style.theme_use("winnative")
                default_map = style.map(".")
                style.map("LegacySmoke.TButton", **default_map)
                assert style.map("LegacySmoke.TButton") == default_map
            finished = tkinter.IntVar(root)
            root.after(1, finished.set, 42)
            root.wait_variable(finished)
            assert finished.get() == 42
        finally:
            root.destroy()

    for extension, module in (
        ("_bz2", "bz2"),
        ("_lzma", "lzma"),
        ("_zstd", "compression.zstd"),
    ):
        if importlib.util.find_spec(extension) is not None:
            codec = importlib.import_module(module)
            data = b"legacy compression\0" * 100
            assert codec.decompress(codec.compress(data)) == data

    if importlib.util.find_spec("_ssl") is not None:
        import _hashlib
        import hashlib
        import ssl
        import warnings

        assert hashlib.sha256 is _hashlib.openssl_sha256
        assert hashlib.sha256(b"abc").hexdigest() == (
            "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"
        )
        assert len(ssl.RAND_bytes(32)) == 32
        with warnings.catch_warnings(record=True):
            context = ssl.create_default_context()
        assert context.verify_mode == ssl.CERT_REQUIRED and context.check_hostname

    if importlib.util.find_spec("_ctypes") is not None:
        import _ctypes_test
        import ctypes
        import nt

        kernel32 = ctypes.WinDLL("kernel32", winmode=nt._LOAD_LIBRARY_SEARCH_SYSTEM32)
        kernel32.GetCurrentProcessId.argtypes = ()
        kernel32.GetCurrentProcessId.restype = ctypes.c_uint32
        assert kernel32.GetCurrentProcessId() == ctypes.c_uint32(os.getpid()).value
        assert ctypes.FormatError(2) != "<no description>"
        if hasattr(kernel32, "AddDllDirectory"):
            with os.add_dll_directory(os.getcwd()):
                pass
        else:
            try:
                os.add_dll_directory(os.getcwd())
            except OSError as exc:
                assert exc.winerror == 120  # ERROR_CALL_NOT_IMPLEMENTED
            else:
                raise AssertionError("AddDllDirectory unexpectedly available")

        dll = ctypes.CDLL(_ctypes_test.__file__)
        callback_type = ctypes.CFUNCTYPE(ctypes.c_int, *(ctypes.c_int,) * 5)
        invoke = dll._testfunc_cbk_reg_int
        invoke.argtypes = (ctypes.c_int,) * 5 + (callback_type,)
        invoke.restype = ctypes.c_int
        # The C function squares the arguments before passing them to the callback.
        assert invoke(1, 2, 3, 4, 5, callback_type(lambda *args: sum(args))) == 55
        stdcall = ctypes.WINFUNCTYPE(ctypes.c_int, ctypes.c_int)(lambda value: value + 1)
        assert stdcall(41) == 42

    if importlib.util.find_spec("_decimal") is not None:
        import _decimal
        import decimal
        import locale

        assert decimal.Decimal is _decimal.Decimal
        value = decimal.Decimal("1.25") + decimal.Decimal("2.75")
        assert value == 4
        assert format(value, "n") == "4.00"
        assert locale.localeconv()["decimal_point"]

    if importlib.util.find_spec("_sqlite3") is not None:
        import sqlite3

        with tempfile.TemporaryDirectory() as directory:
            name = "caf\xe9.db"
            if name.encode("mbcs", "replace").decode("mbcs") != name:
                name = "test.db"
            database = os.path.join(directory, name)
            value = "caf\xe9 \U0001f40d"
            with contextlib.closing(sqlite3.connect(database)) as db:
                db.execute("CREATE TABLE sample (value TEXT)")
                db.execute("INSERT INTO sample VALUES (?)", (value,))
                db.commit()
            with contextlib.closing(sqlite3.connect(database)) as db:
                assert db.execute("SELECT value FROM sample").fetchone() == (value,)
            assert name in os.listdir(directory)
            if sys.getwindowsversion().platform == 1:
                bad_path = os.path.join(directory, "\U0001f40d.db")
                try:
                    with contextlib.closing(sqlite3.connect(bad_path)):
                        raise AssertionError("accepted a SQLite filename outside the ANSI code page")
                except (sqlite3.OperationalError, MemoryError):
                    # SQLite can report filename conversion failure as SQLITE_NOMEM.
                    assert os.listdir(directory) == [name]

    address = "127.0.0.1"
    packed = b"\x7f\0\0\x01"
    assert socket.inet_pton(socket.AF_INET, address) == packed
    assert socket.inet_ntop(socket.AF_INET, packed) == address
    assert socket.getaddrinfo(
        address, 80, socket.AF_INET, socket.SOCK_STREAM, flags=socket.AI_NUMERICHOST
    )[0][4] == (address, 80)
    assert socket.getnameinfo(
        (address, 80), socket.NI_NUMERICHOST | socket.NI_NUMERICSERV
    ) == (address, "80")

    with socket.socket() as listener, socket.socket() as client:
        listener.settimeout(5)
        client.settimeout(5)
        listener.bind((address, 0))
        listener.listen(1)
        client.connect(listener.getsockname())
        peer, _ = listener.accept()
        with peer, peer.makefile("rb") as stream:
            peer.settimeout(5)
            client.sendall(b"tcp\0")
            assert stream.read(4) == b"tcp\0"

    with socket.socket(type=socket.SOCK_DGRAM) as receiver, socket.socket(type=socket.SOCK_DGRAM) as sender:
        receiver.settimeout(5)
        receiver.bind((address, 0))
        sender.sendto(b"udp\0", receiver.getsockname())
        assert receiver.recvfrom(16)[0] == b"udp\0"

    with open(__file__, "rb") as source:
        path_stat = os.stat(__file__)
        fd_stat = os.fstat(source.fileno())
        assert path_stat.st_size == fd_stat.st_size == len(source.read())

    with tempfile.TemporaryDirectory() as directory:
        assert os.listdrives()
        drive, _ = os.path.splitdrive(directory)
        assert os.path.ismount(drive + "\\")
        assert not os.path.ismount(directory)
        original_directory = os.getcwd()
        try:
            os.chdir(directory)
            assert os.path.normcase(os.getcwd()) == os.path.normcase(directory)
        finally:
            os.chdir(original_directory)
        source = os.path.join(directory, "copy-source")
        target = os.path.join(directory, "copy-target")
        with open(source, "wb") as stream:
            stream.write(b"legacy copy")
        assert shutil.copy2(source, target, follow_symlinks=False) == target
        with open(target, "rb") as stream:
            assert stream.read() == b"legacy copy"
        assert os.stat(source).st_mtime == os.stat(target).st_mtime
        path = os.path.join(directory, "chmod.txt")
        with open(path, "wb"):
            pass
        try:
            os.chmod(path, stat.S_IREAD, follow_symlinks=True)
            assert os.stat(path).st_file_attributes & stat.FILE_ATTRIBUTE_READONLY
            os.chmod(path, stat.S_IREAD | stat.S_IWRITE, follow_symlinks=True)
            assert not os.stat(path).st_file_attributes & stat.FILE_ATTRIBUTE_READONLY
            with open(path, "r+b") as stream:
                if sys.getwindowsversion().platform == 1:
                    try:
                        os.fchmod(stream.fileno(), stat.S_IREAD)
                    except OSError as error:
                        assert error.winerror == 120
                    else:
                        raise AssertionError("changed attributes by handle on Win9x")
                else:
                    os.fchmod(stream.fileno(), stat.S_IREAD)
                    assert os.fstat(stream.fileno()).st_file_attributes & stat.FILE_ATTRIBUTE_READONLY
                    os.fchmod(stream.fileno(), stat.S_IREAD | stat.S_IWRITE)
                    assert not os.fstat(stream.fileno()).st_file_attributes & stat.FILE_ATTRIBUTE_READONLY
        finally:
            os.chmod(path, stat.S_IREAD | stat.S_IWRITE)
        path = os.path.join(directory, "map.bin")
        size = mmap.PAGESIZE
        with open(path, "w+b") as first:
            first.truncate(size * 2)
            with open(path, "r+b") as second:
                with mmap.mmap(first.fileno(), size * 2) as left:
                    with mmap.mmap(second.fileno(), size * 2, trackfd=False) as right:
                        left[:4] = b"mmap"
                        assert right[:4] == b"mmap"
                        with open(path, "rb") as readonly:
                            try:
                                mmap.mmap(readonly.fileno(), size, access=mmap.ACCESS_WRITE)
                            except PermissionError:
                                pass
                            else:
                                raise AssertionError("a read-only file obtained a writable view")
                        try:
                            left.resize(size)
                        except OSError:
                            assert os.fstat(first.fileno()).st_size == size * 2
                            assert right[:4] == b"mmap"
                        else:
                            raise AssertionError("resize succeeded with another live view")
                    left.resize(size)
                    assert left.size() == os.fstat(first.fileno()).st_size == size
                    assert left[:4] == b"mmap"

    tag = f"python-mmap-caf\xe9-{os.getpid()}"
    if tag.encode("mbcs", "replace").decode("mbcs") != tag:
        tag = f"python-mmap-{os.getpid()}"
    with mmap.mmap(-1, mmap.PAGESIZE, tagname=tag) as left:
        with mmap.mmap(-1, mmap.PAGESIZE, tagname=tag) as right:
            left[:4] = b"name"
            assert right[:4] == b"name"

    if sys.getwindowsversion().platform == 1:
        import winreg

        try:
            winsound.PlaySound("\U0001f40d.wav", winsound.SND_FILENAME | winsound.SND_NODEFAULT)
        except UnicodeEncodeError:
            pass
        else:
            raise AssertionError("accepted a sound filename outside the ANSI code page")

        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, "Software"):
            pass

        with tempfile.TemporaryDirectory() as directory:
            assert os.path.isdir(directory + "\\")
            assert not os.path.isdir(os.path.join(directory, "missing") + "\\")
            assert not os.path.isdir(os.path.join(directory, "*") + "\\")
            source = os.path.join(directory, "source")
            destination = os.path.join(directory, "destination")
            os.mkdir(source)
            assert stat.S_ISDIR(os.stat(source + "\\").st_mode)
            os.rename(source + "\\", destination)
            os.rmdir(destination)
            if "\xe9".encode("mbcs", "replace").decode("mbcs", "replace") == "\xe9":
                assert "\xe9".encode("mbcs").decode("mbcs") == "\xe9"
                name = "caf\xe9.txt"
            else:
                name = "test.txt"
            path = os.path.join(directory, name)
            try:
                "\U0001f40d".encode("mbcs")
            except UnicodeEncodeError:
                pass
            else:
                raise AssertionError("strict MBCS encoding accepted an unrepresentable character")
            with open(path, "wb") as stream:
                stream.write(b"legacy")
                stream.flush()
                assert os.fstat(stream.fileno()).st_size == 6
            assert name in os.listdir(directory)
            assert not os.path.isdir(path + "\\")
            try:
                os.stat(path + "\\")
            except OSError:
                pass
            else:
                raise AssertionError("accepted a directory separator after a file name")
            with open(path, "rb") as stream:
                assert stream.read() == b"legacy"
            assert os.stat(path).st_size == 6
            os.unlink(path)

            try:
                with open(os.path.join(directory, "\U0001f40d.txt"), "xb"):
                    raise AssertionError("accepted a filename outside the ANSI code page")
            except OSError:
                assert not os.listdir(directory)

    assert len(os.urandom(32)) == 32
    assert time.gmtime(0).tm_year == 1970
    if sys.getwindowsversion().platform == 1:
        date = (12345, 3, 4, 5, 6, 7, 0, 64, 0)
        assert time.strftime("%%%Y\0\U0001f40d %D %e %F %T", date) == (
            "%12345\0\U0001f40d 03/04/45  4 12345-03-04 05:06:07"
        )
        assert time.strftime("%Y", (-1,) + date[1:]) == "-001"
        for date, expected in (
            ((1, 1, 1, 0, 0, 0, 0, 1, -1), "0001-W01-1 (01)"),
            ((2016, 1, 1, 0, 0, 0, 4, 1, -1), "2015-W53-5 (15)"),
            ((2019, 12, 30, 0, 0, 0, 0, 364, -1), "2020-W01-1 (20)"),
            ((2021, 1, 4, 0, 0, 0, 0, 4, -1), "2021-W01-1 (21)"),
        ):
            assert time.strftime("%G-W%V-%u (%g)", date) == expected, date
    if sys.getwindowsversion().platform == 1:
        for utc in (-1, -15_897_600, -2_147_483_648):
            local = time.localtime(utc)
            assert calendar.timegm(local) - utc == local.tm_gmtoff
            assert time.mktime(local) == utc
    seen = []
    thread = threading.Thread(target=seen.append, args=(42,))
    thread.start()
    thread.join(5)
    assert seen == [42]

    before = time.monotonic()
    time.sleep(0.05)
    elapsed = time.monotonic() - before
    assert 0 < elapsed < 5, elapsed

    python = [sys.executable, "-E", "-B", "-c"]
    assert subprocess.run(python + ["raise SystemExit(42)"], timeout=10).returncode == 42
    with tempfile.TemporaryDirectory() as directory:
        value = "caf\xe9"
        if value.encode("mbcs", "replace").decode("mbcs") != value:
            value = "cafe"
        command = (
            "import os, sys; "
            "assert os.environ['LEGACY_TEST'] == sys.argv[1], "
            "(ascii(os.environ['LEGACY_TEST']), ascii(sys.argv[1])); "
            "assert os.path.normcase(os.getcwd()) == os.path.normcase(sys.argv[2]), "
            "(os.getcwd(), sys.argv[2]); "
            "assert os.getppid() == int(sys.argv[3]), (os.getppid(), sys.argv[3]); "
            "sys.stdout.buffer.write(sys.stdin.buffer.read()); "
            "sys.stderr.buffer.write(b'stderr')"
        )
        result = subprocess.run(
            python + [command, value, directory, str(os.getpid())], cwd=directory,
            env={**os.environ, "LEGACY_TEST": value}, input=b"stdin\0",
            capture_output=True, close_fds=False, timeout=10,
        )
        assert result.returncode == 0, result.stderr
        assert result.stdout == b"stdin\0"
        assert result.stderr == b"stderr"

        module_dir = os.path.join(directory, value)
        os.mkdir(module_dir)
        with open(os.path.join(module_dir, "legacy_smoke_module.py"), "w", encoding="ascii") as stream:
            stream.write("raise SystemExit(23)\n")
        result = subprocess.run([sys.executable, "-E", "-B", "-m", "legacy_smoke_module"],
                                cwd=module_dir, timeout=10)
        assert result.returncode == 23, result.returncode

    if sys.getwindowsversion().platform == 1:
        try:
            subprocess.run(python + ["pass", "\U0001f40d"], timeout=10)
        except OSError as error:
            assert error.winerror == 1113  # ERROR_NO_UNICODE_TRANSLATION
        else:
            raise AssertionError("accepted a process argument outside the ANSI code page")

    winver = sys.getwindowsversion()
    if winver.platform == 2 and winver.major < 6:
        try:
            subprocess.run(python + ["pass"], capture_output=True,
                           close_fds=True, timeout=10)
        except NotImplementedError:
            pass
        else:
            raise AssertionError("expected selective handle inheritance to be unavailable")
    # The default permits redirected streams on old NT; explicitly requesting
    # selective inheritance still requires the newer kernel API.
    assert subprocess.check_output(python + ["print(42)"], timeout=10).strip() == b"42"

    with tempfile.TemporaryDirectory(dir=os.getcwd()) as directory:
        name = "venv caf\xe9"
        if name.encode("mbcs", "replace").decode("mbcs") != name:
            name = "venv folder"
        environment = os.path.join(directory, name)
        subprocess.run(
            [sys.executable, "-E", "-B", "-m", "venv", "--without-pip", environment],
            check=True, timeout=15,
        )
        scripts = os.path.join(environment, "Scripts")
        encoding = "mbcs" if sys.getwindowsversion().platform == 1 else "utf-8"
        with open(os.path.join(scripts, "activate.bat"), encoding=encoding) as stream:
            assert "__VENV_DIR__" not in stream.read()
        for executable in ("python.exe", "pythonw.exe"):
            marker = os.path.join(environment, executable + ".txt")
            command = (
                "import pyexpat, sys; from pathlib import Path; "
                "Path(sys.argv[1]).write_text(sys.prefix, encoding='utf-8')"
            )
            subprocess.run(
                [os.path.join(scripts, executable), "-E", "-B", "-c", command, marker],
                check=True, timeout=15,
            )
            with open(marker, encoding="utf-8") as stream:
                assert os.path.realpath(stream.read()) == os.path.realpath(environment)

    import asyncio
    assert asyncio.run(async_check()) == 42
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

    print(sys.version)
    print(sys.getwindowsversion())
    print("Windows runtime smoke checks passed")


if __name__ == "__main__":
    main()
