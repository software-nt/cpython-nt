"""Exercise the consolidated Python 2 package's offline pip and launchers."""
from __future__ import print_function

from base64 import urlsafe_b64encode
from hashlib import sha256
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
from zipfile import ZIP_DEFLATED, ZipFile


def run(command, expected=0, cwd=None):
    process = subprocess.Popen(command, cwd=cwd)
    deadline = time.time() + 120
    while process.poll() is None:
        if time.time() >= deadline:
            process.terminate()
            process.wait()
            raise RuntimeError('command timed out: %r' % command)
        time.sleep(0.05)
    if process.returncode != expected:
        raise RuntimeError('command returned %s: %r' % (process.returncode, command))


def make_wheel(directory):
    name = 'cp_legacy_smoke'
    info = name + '-1.0.dist-info'
    files = {
        name + '.py': b'''import json
import sys

def main():
    args = [arg.decode(sys.getfilesystemencoding()) for arg in sys.argv[2:]]
    with open(sys.argv[1], 'wb') as stream:
        stream.write(json.dumps(args))
    return 17
''',
        info + '/METADATA': b'Metadata-Version: 2.1\nName: cp-legacy-smoke\nVersion: 1.0\n',
        info + '/WHEEL': b'Wheel-Version: 1.0\nRoot-Is-Purelib: true\nTag: py2-none-any\n',
        info + '/entry_points.txt': b'''[console_scripts]
legacy-console = cp_legacy_smoke:main
[gui_scripts]
legacy-gui = cp_legacy_smoke:main
''',
    }
    path = os.path.join(directory, name + '-1.0-py2-none-any.whl')
    with ZipFile(path, 'w') as wheel:
        record = []
        for filename, data in sorted(files.items()):
            wheel.writestr(filename, data)
            digest = urlsafe_b64encode(sha256(data).digest()).rstrip(b'=').decode('ascii')
            record.append('%s,sha256=%s,%d\n' % (filename, digest, len(data)))
        record.append(info + '/RECORD,,\n')
        wheel.writestr(info + '/RECORD', ''.join(record))
    return path


def main():
    original_env = os.environ.copy()
    directory = tempfile.mkdtemp(dir=os.getcwd())
    try:
        name = u'pip caf\xe9'
        if name.encode('mbcs').decode('mbcs') != name:
            name = u'pip env'
        package = os.path.join(directory, name.encode('mbcs'))
        os.mkdir(package)
        source = os.path.dirname(sys.executable)
        for filename in os.listdir(source):
            if filename.lower().endswith(('.exe', '.dll', '.pyd', '.zip', '.com')):
                shutil.copy2(os.path.join(source, filename), package)
        os.mkdir(os.path.join(package, 'Lib'))
        shutil.copy2(os.path.join(source, 'Lib', 'os.py'), os.path.join(package, 'Lib'))
        if os.path.isdir(os.path.join(source, 'Lib', 'encodings')):
            # Test-enabled packages keep their library on disk. Make a compact
            # independent copy so this check also exercises pip without tests.
            with ZipFile(os.path.join(package, 'python27.zip'), 'w', ZIP_DEFLATED) as archive:
                for parent, directories, filenames in os.walk(os.path.join(source, 'Lib')):
                    directories[:] = [name for name in directories
                                      if name not in ('test', 'tests', '__pycache__', 'site-packages')]
                    for filename in filenames:
                        if filename.endswith(('.pyc', '.pyo')):
                            continue
                        path = os.path.join(parent, filename)
                        archive.write(path, os.path.relpath(path, os.path.join(source, 'Lib')))
        python = os.path.join(package, 'python.exe')
        os.environ['PYTHONNOUSERSITE'] = '1'
        os.environ.pop('PYTHONPATH', None)
        os.environ.pop('PYTHONHOME', None)
        run([python, '-E', '-s', '-B', '-m', 'ensurepip'])
        scripts = os.path.join(package, 'Scripts')
        pip = [os.path.join(scripts, 'pip.exe'), '--isolated', '--disable-pip-version-check']
        run(pip + ['--version'])
        run(pip + ['install', '--no-index', '--no-cache-dir', make_wheel(directory)])
        args = [u'', name, u'with "quotes"', u'trailing space\\']
        for script in ('legacy-console.exe', 'legacy-gui.exe'):
            output = os.path.join(directory, script + '.json')
            run([os.path.join(scripts, script), output] + [arg.encode('mbcs') for arg in args], 17)
            with open(output, 'rb') as stream:
                assert json.load(stream) == args, script
        # setuptools writes a separate script beside its own launcher.
        project = os.path.join(directory, 'project')
        os.mkdir(project)
        with open(os.path.join(project, 'setup.py'), 'wb') as stream:
            stream.write(b"from setuptools import setup\n"
                         b"setup(name='cp-legacy-sidecar', version='1.0',"
                         b" entry_points={'console_scripts':"
                         b" ['legacy-sidecar = cp_legacy_smoke:main']})\n")
        run([python, '-E', '-s', '-B', 'setup.py', '-q', 'develop'], cwd=project)
        assert os.path.exists(os.path.join(scripts, 'legacy-sidecar-script.py'))
        output = os.path.join(directory, 'sidecar.json')
        run([os.path.join(scripts, 'legacy-sidecar.exe'), output] +
            [arg.encode('mbcs') for arg in args], 17)
        with open(output, 'rb') as stream:
            assert json.load(stream) == args
        run(pip + ['uninstall', '-y', 'cp-legacy-smoke'])
        assert not os.path.exists(os.path.join(scripts, 'legacy-console.exe'))
        assert not os.path.exists(os.path.join(scripts, 'legacy-gui.exe'))
        print('Python 2 offline pip and script launchers passed')
    finally:
        os.environ.clear()
        os.environ.update(original_env)
        shutil.rmtree(directory)


if __name__ == '__main__':
    main()
