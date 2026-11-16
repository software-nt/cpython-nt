"""Adapt the bundled pip wheel when building the legacy Windows package."""

from base64 import urlsafe_b64encode
import csv
from hashlib import sha256
from io import BytesIO, StringIO
from zipfile import ZipFile


APPDATA_FALLBACK = '''_LEGACY_APPDATA = {
    "CSIDL_APPDATA": (0x1A, "APPDATA", ("Application Data",)),
    "CSIDL_LOCAL_APPDATA": (0x1C, "LOCALAPPDATA", ("Local Settings", "Application Data")),
    "CSIDL_COMMON_APPDATA": (0x23, "ALLUSERSPROFILE", ("All Users", "Application Data")),
}


def _get_legacy_shell_folder(csidl: int) -> str | None:
    try:
        from ctypes import WinDLL, create_string_buffer, create_unicode_buffer
    except ImportError:
        return None

    win9x = sys.getwindowsversion().platform == 1
    for name in ("shell32.dll", "shfolder.dll"):
        try:
            shell = WinDLL(name)
        except OSError:
            continue
        if not win9x:
            query = getattr(shell, "SHGetFolderPathW", None)
            if query is not None:
                path = create_unicode_buffer(260)
                if query(None, csidl, None, 0, path) == 0 and path.value:
                    return path.value
        query = getattr(shell, "SHGetFolderPathA", None)
        if query is not None:
            path = create_string_buffer(260)
            if query(None, csidl, None, 0, path) == 0 and path.value:
                return path.value.decode("mbcs")
    return None


def _get_legacy_appdata(csidl_name: str) -> str:
    csidl, env_var, suffix = _LEGACY_APPDATA[csidl_name]
    if path := _get_legacy_shell_folder(csidl):
        return path

    try:
        path = get_win_folder_from_registry(csidl_name)
    except OSError:
        pass
    else:
        if _is_fully_qualified(path):
            return path

    path = os.environ.get(env_var, "")
    if _is_fully_qualified(path):
        if csidl_name == "CSIDL_COMMON_APPDATA":
            return os.path.join(path, "Application Data")
        return path
    if csidl_name != "CSIDL_COMMON_APPDATA":
        profile = os.environ.get("USERPROFILE", "")
        if _is_fully_qualified(profile):
            return os.path.join(profile, *suffix)
    return os.path.join(os.environ["windir"], *suffix)


'''


def replace_once(source, marker, replacement, filename):
    if source.count(marker) != 1:
        raise ValueError(f"Legacy pip patch no longer matches {filename}: {marker!r}")
    return source.replace(marker, replacement, 1)


def patch_pip_wheel(wheel, launchers):
    platformdirs = "pip/_vendor/platformdirs/windows.py"
    truststore = "pip/_vendor/truststore/__init__.py"
    installer = "pip/_internal/operations/install/wheel.py"
    import_truststore = "from ._api import SSLContext, extract_from_ssl, inject_into_ssl"
    edits = (
        (platformdirs, "def _is_fully_qualified(", APPDATA_FALLBACK + "def _is_fully_qualified("),
        (platformdirs, "    return _resolve_win_folder(csidl_name)", '''\
    if (sys.platform == "win32" and sys.getwindowsversion().major < 6
            and csidl_name in _LEGACY_APPDATA):
        return _get_legacy_appdata(csidl_name)
    return _resolve_win_folder(csidl_name)'''),
        (truststore, import_truststore, f'''\
try:
    {import_truststore}
except (AttributeError, OSError) as error:
    if _sys.platform == "win32" and _sys.getwindowsversion().major < 6:
        raise ImportError("required system certificate API is unavailable") from error
    raise'''),
        (installer, "    for file in files:\n        # directory creation", '''\
    win9x = sys.platform == "win32" and sys.getwindowsversion().platform == 1
    for file in files:
        # Generate RECORD once on Windows 9x, where renaming a file over an
        # existing file fails. The original RECORD stays readable in the wheel.
        if win9x and file.src_record_path == f"{info_dir}/RECORD":
            record_installed(file.src_record_path, file.dest_path)
            continue
        # directory creation'''),
    )

    buffer = BytesIO()
    with ZipFile(wheel) as source:
        changes = {}
        for filename, marker, replacement in edits:
            data = changes.get(filename)
            if data is None:
                data = source.read(filename)
            changes[filename] = replace_once(
                data.decode("utf-8"), marker, replacement, filename,
            ).encode("utf-8")
        for launcher in launchers:
            name = f"pip/_vendor/distlib/{launcher.name}"
            source.getinfo(name)
            changes[name] = launcher.read_bytes()

        record, = (name for name in source.namelist() if name.endswith(".dist-info/RECORD"))
        rows = csv.reader(StringIO(source.read(record).decode("utf-8"), newline=""))
        output = StringIO(newline="")
        writer = csv.writer(output, lineterminator="\n")
        for path, digest, size in rows:
            if path in changes:
                data = changes[path]
                encoded = urlsafe_b64encode(sha256(data).digest()).rstrip(b"=")
                digest = "sha256=" + encoded.decode("ascii")
                size = len(data)
            writer.writerow((path, digest, size))
        changes[record] = output.getvalue().encode("utf-8")

        with ZipFile(buffer, "w") as target:
            for entry in source.infolist():
                data = changes.get(entry.filename)
                if data is None:
                    data = source.read(entry)
                target.writestr(entry, data)
    return buffer.getvalue()
