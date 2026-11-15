"""Run with the packaged legacy Python from its directory."""

import json
import math
import os
import struct
import sys
import threading
import time


assert sys.platform == "win32"
assert struct.calcsize("P") == 4
assert "site" in sys.modules
assert math.sqrt(1764) == 42
assert json.loads('{"answer": 42}')["answer"] == 42
assert compile(r"'\N{SNAKE}'", "<smoke>", "eval").co_consts[0] == "\U0001f40d"
assert os.path.normcase("DIR/FILE.TXT") == "dir\\file.txt"

with open(__file__, "rb") as source:
    path_stat = os.stat(__file__)
    fd_stat = os.fstat(source.fileno())
    assert path_stat.st_size == fd_stat.st_size == len(source.read())

assert len(os.urandom(32)) == 32
assert time.gmtime(0).tm_year == 1970
seen = []
thread = threading.Thread(target=seen.append, args=(42,))
thread.start()
thread.join(5)
assert seen == [42]

before = time.monotonic()
time.sleep(0.05)
assert time.monotonic() > before

print(sys.version)
print(sys.getwindowsversion())
print("Legacy NT startup smoke passed")
