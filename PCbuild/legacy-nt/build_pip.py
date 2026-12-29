"""Adapt copies of Python 2's bundled wheels for the consolidated Windows build."""

from base64 import urlsafe_b64encode
import csv
from hashlib import sha256
from io import BytesIO, StringIO
from zipfile import ZipFile


APPDATA_FALLBACK = '''def _legacy_win_folder(csidl_name):
    import os
    import sys
    try:
        import ctypes
    except ImportError:
        ctypes = None

    folders = {
        "CSIDL_APPDATA": (26, "APPDATA", ("Application Data",)),
        "CSIDL_LOCAL_APPDATA": (28, "LOCALAPPDATA", ("Local Settings", "Application Data")),
        "CSIDL_COMMON_APPDATA": (35, "ALLUSERSPROFILE", ("All Users", "Application Data")),
    }
    csidl, variable, suffix = folders[csidl_name]
    for name in (("shell32.dll", "shfolder.dll") if ctypes else ()):
        try:
            shell = ctypes.WinDLL(name)
        except OSError:
            continue
        if sys.getwindowsversion()[3] != 1:
            query = getattr(shell, "SHGetFolderPathW", None)
            if query is not None:
                path = ctypes.create_unicode_buffer(260)
                if query(None, csidl, None, 0, path) == 0 and path.value:
                    return path.value
        query = getattr(shell, "SHGetFolderPathA", None)
        if query is not None:
            path = ctypes.create_string_buffer(260)
            if query(None, csidl, None, 0, path) == 0 and path.value:
                return path.value.decode("mbcs")
    try:
        path = _get_win_folder_from_registry_native(csidl_name)
        if os.path.isabs(path):
            return path
    except (OSError, WindowsError):
        pass
    path = os.environ.get(variable, "")
    if os.path.isabs(path):
        if csidl_name == "CSIDL_COMMON_APPDATA":
            path = os.path.join(path, "Application Data")
        return path
    profile = os.environ.get("USERPROFILE", "")
    if csidl_name != "CSIDL_COMMON_APPDATA" and os.path.isabs(profile):
        return os.path.join(profile, *suffix)
    return os.path.join(os.environ["windir"], *suffix)


'''


def patch_bundled_wheel(wheel, launchers):
    """Preserve source wheels and update RECORD hashes for changed members."""
    changes = {}
    with ZipFile(wheel) as source:
        for name in source.namelist():
            if name.endswith("/appdirs.py"):
                text = source.read(name).decode("utf-8")
                marker = "def _get_win_folder_with_ctypes(csidl_name):\n"
                if text.count(marker) != 1:
                    raise ValueError("Unexpected appdirs implementation: " + name)
                replacement = APPDATA_FALLBACK + marker + '''\
    import sys
    if sys.platform == "win32" and sys.getwindowsversion()[0] < 6:
        return _legacy_win_folder(csidl_name)
'''
                text = text.replace(marker, replacement)
                registry = "def _get_win_folder_from_registry(csidl_name):\n"
                if text.count(registry) != 1:
                    raise ValueError("Unexpected appdirs registry fallback: " + name)
                text = text.replace(registry, '''\
def _get_win_folder_from_registry(csidl_name):
    import sys
    if sys.platform == "win32" and sys.getwindowsversion()[0] < 6:
        return _legacy_win_folder(csidl_name)
    return _get_win_folder_from_registry_native(csidl_name)


def _get_win_folder_from_registry_native(csidl_name):
''')
                changes[name] = text.encode("utf-8")
            elif name in ("pip/_vendor/distlib/t32.exe", "pip/_vendor/distlib/w32.exe"):
                changes[name] = launchers[name.rsplit("/", 1)[1]].read_bytes()
            elif name in ("setuptools/cli.exe", "setuptools/cli-32.exe",
                          "setuptools/gui.exe", "setuptools/gui-32.exe"):
                kind = "w32.exe" if "/gui" in name else "t32.exe"
                changes[name] = launchers[kind].read_bytes()
        record, = (name for name in source.namelist() if name.endswith(".dist-info/RECORD"))
        rows = csv.reader(StringIO(source.read(record).decode("utf-8"), newline=""))
        output = StringIO(newline="")
        writer = csv.writer(output, lineterminator="\n")
        for name, digest, size in rows:
            if name in changes:
                data = changes[name]
                digest = "sha256=" + urlsafe_b64encode(sha256(data).digest()).rstrip(b"=").decode("ascii")
                size = str(len(data))
            writer.writerow((name, digest, size))
        changes[record] = output.getvalue().encode("utf-8")
        result = BytesIO()
        with ZipFile(result, "w") as target:
            for entry in source.infolist():
                target.writestr(entry, changes.get(entry.filename, source.read(entry.filename)))
    return result.getvalue()
