"""Test the legacy package's offline pip bootstrap and script launchers."""

from base64 import urlsafe_b64encode
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import tempfile
import venv
from zipfile import ZipFile


def make_wheel(directory):
    name = "cp_legacy_smoke"
    info = f"{name}-1.0.dist-info"
    files = {
        f"{name}.py": b"""\
import json
from pathlib import Path
import sys

def main():
    Path(sys.argv[1]).write_text(json.dumps(sys.argv[2:]), encoding="ascii")
    return 17
""",
        f"{info}/METADATA": b"Metadata-Version: 2.1\nName: cp-legacy-smoke\nVersion: 1.0\n",
        f"{info}/WHEEL": b"Wheel-Version: 1.0\nRoot-Is-Purelib: true\nTag: py3-none-any\n",
        f"{info}/entry_points.txt": b"""\
[console_scripts]
legacy-console = cp_legacy_smoke:main
[gui_scripts]
legacy-gui = cp_legacy_smoke:main
""",
    }
    path = directory / f"{name}-1.0-py3-none-any.whl"
    with ZipFile(path, "w") as wheel:
        record = []
        for filename, data in files.items():
            wheel.writestr(filename, data)
            digest = urlsafe_b64encode(sha256(data).digest()).rstrip(b"=").decode("ascii")
            record.append(f"{filename},sha256={digest},{len(data)}\n")
        record.append(f"{info}/RECORD,,\n")
        wheel.writestr(f"{info}/RECORD", "".join(record))
    return path


def main():
    with tempfile.TemporaryDirectory(dir=os.getcwd()) as directory:
        directory = Path(directory)
        name = "pip caf\xe9"
        if name.encode("mbcs", "replace").decode("mbcs") != name:
            name = "pip env"
        environment = directory / name
        venv.create(environment, with_pip=True)
        scripts = environment / "Scripts"
        subprocess.run([scripts / "python.exe", "-I", "-B", "-m", "pip", "--version"],
                       check=True, timeout=30)
        pip = [scripts / "pip.exe", "--disable-pip-version-check"]
        subprocess.run([*pip, "--version"], check=True, timeout=30)
        subprocess.run([*pip, "install", "--no-index", "--no-cache-dir", make_wheel(directory)],
                       check=True, timeout=30)

        args = ["", name, 'with "quotes"', "trailing space\\"]
        for script in ("legacy-console.exe", "legacy-gui.exe"):
            output = directory / (script + ".json")
            result = subprocess.run([scripts / script, output, *args], timeout=30)
            assert result.returncode == 17, (script, result.returncode)
            assert json.loads(output.read_text(encoding="ascii")) == args, script

        subprocess.run([*pip, "uninstall", "-y", "cp-legacy-smoke"], check=True, timeout=30)
        assert not (scripts / "legacy-console.exe").exists()
        assert not (scripts / "legacy-gui.exe").exists()
    print("Legacy Windows pip smoke passed", flush=True)


if __name__ == "__main__":
    main()
