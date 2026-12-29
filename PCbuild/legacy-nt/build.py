"""Cross-build Python 2 for Windows 95/98, NT 4, NT 5, NT 6, and newer."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path, PureWindowsPath
import re
import shutil
import struct
import subprocess
import xml.etree.ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile

from build_pip import patch_bundled_wheel


HERE = Path(__file__).resolve().parent
PCBUILD = HERE.parent
SOURCE = PCBUILD.parent
MSBUILD = {"ms": "http://schemas.microsoft.com/developer/msbuild/2003"}
LINK_FLAGS = [
    "-static-libgcc", "-Wl,--major-os-version,4,--minor-os-version,0",
    "-Wl,--major-subsystem-version,4,--minor-subsystem-version,0",
]
COMPILE_FLAGS = [
    "-std=gnu99", "-O2", "-fno-strict-aliasing", "-fwrapv", "-fexcess-precision=standard",
    "-mfpmath=387", "-mno-sse", "-mno-sse2",
    "-DHAVE_GCC_ASM_FOR_X87=1",
    "-DWIN32", "-DNDEBUG", "-D_WIN32_WINNT=0x0500", "-DWINVER=0x0500",
    "-DNTDDI_VERSION=0x05000400", "-DPy_LEGACY_WINDOWS", "-DPy_WIN9X_DOS_UTIME",
    "-D_USE_32BIT_TIME_T", "-D__USE_MINGW_ANSI_STDIO=0", '-DMS_DLL_ID="2.7"',
]


def project_sources(project, properties=None):
    project_file = ET.parse(PCBUILD / (project + ".vcxproj"))
    properties = properties or {}
    sources = []
    for node in project_file.findall("./ms:ItemGroup/ms:ClCompile", MSBUILD):
        root, *parts = PureWindowsPath(node.attrib["Include"]).parts
        if root == "..":
            parent = SOURCE
        else:
            parent = properties[root]
        sources.append(parent.joinpath(*parts))
    return sources


def check_image_tls(path):
    image = path.read_bytes()
    offset = struct.unpack_from("<I", image, 0x3c)[0]
    if image[offset:offset + 6] != b"PE\0\0\x4c\x01":
        raise ValueError("Expected a PE32 x86 image: " + str(path))
    optional = offset + 24
    if struct.unpack_from("<H", image, optional)[0] != 0x10b:
        raise ValueError("Expected a PE32 optional header: " + str(path))
    if struct.unpack_from("<II", image, optional + 96 + 8 * 9) != (0, 0):
        raise ValueError("DLL has a PE TLS directory, which Win95 rejects: " + str(path))


def sqlite_universal_source(dependency, output):
    """Keep SQLite's NT features and select the restricted VFS on Win9x."""
    text = (dependency / "sqlite3.c").read_text(encoding="utf-8")
    for name in ("winIoMethod", "winIoNolockMethod"):
        old = "static const sqlite3_io_methods " + name + " = {"
        if text.count(old) != 1:
            raise ValueError("SQLite I/O table not found: " + name)
        text = text.replace(old, old.replace("const ", ""))
    old = "  /* get memory map allocation granularity */"
    if text.count(old) != 1:
        raise ValueError("SQLite Windows VFS initialization not found")
    text = text.replace(old,
        "  /* Win9x has no NT shared-memory locks or file mapping backend. */\n"
        "  if( !osIsNT() ){\n"
        "    winIoMethod.iVersion = winIoNolockMethod.iVersion = 1;\n"
        "    sqlite3GlobalConfig.szMmap = sqlite3GlobalConfig.mxMmap = 0;\n"
        "  }\n\n" + old)
    source = output / "sqlite3-universal.c"
    source.write_text(text, encoding="utf-8")
    return source


def build(args):
    if not args.test_modules and (args.output / "bin/Lib/test").is_dir():
        raise ValueError("--output holds a --test-modules package; use another directory")
    toolchain = args.toolchain.resolve()
    output = args.output.resolve()
    bin_dir = output / "bin"
    obj_dir = output / "obj"
    bin_dir.mkdir(parents=True, exist_ok=True)
    obj_dir.mkdir(parents=True, exist_ok=True)

    def run(tool, arguments, *, capture=False):
        command = [str(toolchain / tool), *map(str, arguments)]
        return subprocess.run(command, check=True, text=True, capture_output=capture).stdout

    if run("gcc.exe", ["-dumpmachine"], capture=True).strip() != "i686-w64-mingw32":
        raise ValueError("Expected the i686 MinGW-w64 compiler")

    arch_flags = ["-march=" + args.arch]
    arch_libraries = []
    if args.arch == "i486":
        # The i686 runtime supplies these math functions with i686 x87
        # comparisons. Use the system CRT exports for the i486 build.
        exports = obj_dir / "crt-math.def"
        exports.write_text("LIBRARY msvcrt.dll\nEXPORTS\nldexp\npow\nexp\nsqrt\n",
                           encoding="ascii")
        math_import = obj_dir / "libcrt-math.a"
        run("dlltool.exe", ["-d", exports, "-l", math_import])
        arch_libraries.append(math_import)
        # Keep GCC from substituting the i686 runtime's integer-power helper.
        arch_flags.append("-fno-builtin-pow")

    def compile_sources(name, sources, flags=()):
        objects = []
        commands = []
        for source in sources:
            obj = obj_dir / name / source.with_suffix(".o").name
            obj.parent.mkdir(parents=True, exist_ok=True)
            objects.append(obj)
            commands.append([
                *COMPILE_FLAGS, *arch_flags,
                "-I" + str(SOURCE / "PC"), "-I" + str(SOURCE / "Include"),
                *flags, "-c", source, "-o", obj,
            ])
        print("Compiling " + name, flush=True)
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            list(pool.map(lambda command: run("gcc.exe", command), commands))
        return objects

    def link(name, objects, flags=(), *, shared=False, directory=bin_dir):
        path = directory / name
        response = obj_dir / (name + ".rsp")
        response.write_text("\n".join('"' + obj.as_posix() + '"' for obj in objects),
                            encoding="utf-8")
        run("gcc.exe", [
            *LINK_FLAGS, "-o", path, "@" + str(response), *flags, *arch_libraries,
        ])
        if shared:
            check_image_tls(path)
        return path

    no_tls, = compile_sources("mingw_no_tls", [HERE / "win9x_no_image_tls.c"])
    # The DOS helper uses only section-relative constants, with no relocations.
    dos_object = obj_dir / "win9x_utime.o"
    run("as.exe", ["--32", HERE / "win9x_utime.s", "-o", dos_object])
    run("objcopy.exe", ["-O", "binary", "--only-section=.text", dos_object,
                        bin_dir / "PYUTIME.COM"])
    resource_script = obj_dir / "python_nt.rc"
    resource_script.write_bytes((SOURCE / "PC/python_nt.rc").read_bytes())
    (obj_dir / "pythonnt_rc.h").write_text(
        "#define FIELD3 (1000*PY_MICRO_VERSION + 10*PY_RELEASE_LEVEL + PY_RELEASE_SERIAL)\n"
        '#define MS_DLL_ID "2.7"\n'
        '#define PYTHON_DLL_NAME "python27.dll"\n',
        encoding="ascii",
    )
    resource = obj_dir / "python_nt.o"
    run("windres.exe", [
        "-I", SOURCE / "Include", "-O", "coff", resource_script, resource,
    ])
    core = compile_sources(
        "pythoncore", project_sources("pythoncore") + [SOURCE / "Modules/getbuildinfo.c",
                                                       HERE / "win9x_utime.c"],
        ["-DPy_BUILD_CORE", "-D_USRDLL", "-I" + str(SOURCE / "Python"),
         "-I" + str(SOURCE / "Modules/zlib")],
    )
    python_lib = obj_dir / "libpython27.a"
    dll = link("python27.dll", [*core, resource, no_tls], [
        "-shared", "-Wl,--out-implib," + str(python_lib),
        "-lversion", "-ladvapi32", "-lshell32", "-luser32",
    ], shared=True)
    imports = run("objdump.exe", ["-p", dll], capture=True)
    dll_names = set(re.findall(r"dll name: (\S+)", imports.lower()))
    if "msvcrt.dll" not in dll_names or any(
        name == "ucrtbase.dll" or name.startswith("api-ms-win-crt-") for name in dll_names
    ):
        raise ValueError("Expected the system MSVCRT build of MinGW-w64")

    for project, flags in (("python", ["-mconsole"]), ("pythonw", ["-mwindows"])):
        objects = compile_sources(project, project_sources(project))
        link(project + ".exe", objects + [python_lib], flags)
    objects = compile_sources("w9xpopen", project_sources("w9xpopen"))
    link("w9xpopen.exe", objects, ["-mconsole", "-luser32"])

    expat = ["-DXML_STATIC", "-I" + str(SOURCE / "Modules/expat")]
    extensions = [
        ("_socket", [], ["-lws2_32"]),
        ("select", [], ["-lws2_32"]),
        ("unicodedata", [], []),
        ("pyexpat", [*expat, "-DPYEXPAT_EXPORTS"], []),
        ("_elementtree", [*expat, "-DUSE_PYEXPAT_CAPI"], []),
        ("_multiprocessing", [], ["-lws2_32"]),
        ("winsound", [], ["-lwinmm"]),
    ]
    if args.test_modules:
        extensions.append(("_testcapi", [], []))
    if args.msi:
        extensions.append(("_msi", [], ["-lcabinet", "-lmsi", "-lrpcrt4"]))
    for name, flags, libraries in extensions:
        objects = compile_sources(name, project_sources(name), flags)
        link(name + ".pyd", [*objects, no_tls, python_lib], ["-shared", *libraries], shared=True)

    if args.bzip2:
        dependency = args.bzip2.resolve()
        objects = compile_sources(
            "bz2", project_sources("bz2", {"$(bz2Dir)": dependency}),
            ["-I" + str(dependency), "-D_FILE_OFFSET_BITS=64"],
        )
        link("bz2.pyd", [*objects, no_tls, python_lib], ["-shared"], shared=True)

    if args.sqlite3:
        dependency = args.sqlite3.resolve()
        # Keep NT Unicode paths, WAL and mmap without imposing them on Win9x.
        engine = compile_sources(
            "sqlite3", [sqlite_universal_source(dependency, obj_dir)],
            ["-include", HERE / "sqlite_win9x.h", "-DSQLITE_OS_WINNT=1",
             "-DSQLITE_WIN32_GETVERSIONEX=1", "-DSQLITE_LEGACY_UNIVERSAL"],
        )
        objects = compile_sources(
            "_sqlite3", project_sources("_sqlite3"),
            ["-I" + str(dependency), '-DMODULE_NAME="sqlite3"'],
        )
        link("_sqlite3.pyd", [*objects, *engine, no_tls, python_lib], ["-shared"], shared=True)

    if args.ctypes:
        ffi = SOURCE / "Modules/_ctypes/libffi_msvc"
        # Match the Windows calling convention and long double representation.
        flags = ["-I" + str(ffi), "-mlong-double-64"]
        sources = [ffi / "win32.S" if source == ffi / "win32.c" else source
                   for source in project_sources("_ctypes")]
        objects = compile_sources("_ctypes", sources, flags)
        # GetErrorInfo is in OLEAUT32 on Windows 95.
        link("_ctypes.pyd", [*objects, no_tls, python_lib],
             ["-shared", "-loleaut32", "-lole32", "-luuid"], shared=True)
        objects = compile_sources("_ctypes_test", project_sources("_ctypes_test"), flags)
        link("_ctypes_test.pyd", [*objects, no_tls, python_lib],
             ["-shared", "-loleaut32", "-Wl,--add-stdcall-alias"], shared=True)

    if args.bsddb:
        dependency = args.bsddb.resolve()
        headers = obj_dir / "bsddb-headers"
        headers.mkdir(exist_ok=True)
        for header in (dependency / "build_windows").glob("*.h"):
            contents = header.read_bytes()
            if header.name == "db_config.h":
                contents = contents.replace(b"#define HAVE_MUTEX_WIN32 1",
                                            b"#define HAVE_MUTEX_WIN32_GCC 1")
            (headers / header.name).write_bytes(contents)
        (headers / "windows.h").write_bytes((HERE / "bsddb_win9x.h").read_bytes())
        sources = project_sources("_bsddb", {"$(bsddbDir)": dependency})
        flags = ["-I" + str(headers), "-I" + str(dependency)]
        wrapper = compile_sources("_bsddb", [source for source in sources
                                             if dependency not in source.parents], flags)
        # Berkeley DB's Windows headers set their own _WIN32_WINNT.
        engine = compile_sources("bsddb", [source for source in sources
                                            if dependency in source.parents],
                                 [*flags, "-U_WIN32_WINNT", "-UWINVER", "-UNTDDI_VERSION"])
        link("_bsddb.pyd", [*wrapper, *engine, no_tls, python_lib],
             ["-shared", "-lws2_32"], shared=True)

    if args.openssl:
        dependency = args.openssl.resolve()
        flags = ["-I" + str(dependency / "include"), "-DWIN32_LEAN_AND_MEAN"]
        libraries = [dependency / "libssl.a", dependency / "libcrypto.a"]
        for name in ("_ssl", "_hashlib"):
            objects = compile_sources(name, project_sources(name), flags)
            link(name + ".pyd", [*objects, no_tls, python_lib, *libraries],
                 ["-shared", "-lws2_32", "-lgdi32", "-lcrypt32"], shared=True)

    if args.tcltk:
        dependency = args.tcltk.resolve()
        version = re.search(r'^#define\s+TCL_VERSION\s+"(8\.[45])"',
                            (dependency / "include/tcl.h").read_text(), re.M)
        if version is None:
            raise ValueError("Expected a Tcl/Tk 8.4 or 8.5 prefix")
        version = version[1]
        libraries = []
        for name in ("tk", "tcl"):
            stem = name + version.replace(".", "")
            libraries.append(next(path for path in (
                dependency / "lib" / ("lib" + stem + ".dll.a"),
                dependency / "lib" / ("lib" + stem + ".a"),
            ) if path.is_file()))
        objects = compile_sources("_tkinter", project_sources("_tkinter"),
                                  ["-I" + str(dependency / "include"), "-DWITH_APPINIT"])
        link("_tkinter.pyd", [*objects, no_tls, python_lib, *libraries],
             ["-shared"], shared=True)
        for name in ("tcl" + version.replace(".", "") + ".dll",
                     "tk" + version.replace(".", "") + ".dll"):
            runtime = dependency / "bin" / name
            check_image_tls(runtime)
            shutil.copy2(runtime, bin_dir)
        for package in ("tcl" + version, "tk" + version, "Tix8.4.3"):
            scripts = dependency / "lib" / package
            if package == "Tix8.4.3" and not scripts.is_dir():
                continue
            for runtime in scripts.rglob("*.dll"):
                check_image_tls(runtime)
            shutil.copytree(scripts, bin_dir / "tcl" / package, dirs_exist_ok=True)

    library = SOURCE / "Lib"
    launchers = {}
    launcher_dir = obj_dir / "script-launchers"
    launcher_dir.mkdir(exist_ok=True)
    for name, flags in (("t32.exe", ["-mconsole"]),
                        ("w32.exe", ["-mwindows", "-D_WINDOWS"])):
        objects = compile_sources(name, [SOURCE / "PC/pip_launcher.c"], flags)
        launchers[name] = link(name, objects, [*flags, "-Wl,--strip-all"], directory=launcher_dir)
    # Anchor sys.prefix to this package rather than an installed Python or
    # a source checkout found farther up the executable's directory tree.
    package_lib = bin_dir / "Lib"
    package_lib.mkdir(exist_ok=True)
    shutil.copy2(library / "os.py", package_lib)
    shutil.copy2(SOURCE / "LICENSE", bin_dir / "LICENSE.txt")
    shutil.copytree(SOURCE / "Include", bin_dir / "Include", dirs_exist_ok=True)
    # SDK consumers must use the same time_t ABI and compatibility exports.
    (bin_dir / "Include/pyconfig.h").write_text(
        '#define Py_LEGACY_WINDOWS 1\n#define _USE_32BIT_TIME_T 1\n' +
        (SOURCE / "PC/pyconfig.h").read_text(), encoding="utf-8")
    (bin_dir / "libs").mkdir(exist_ok=True)
    shutil.copy2(python_lib, bin_dir / "libs/libpython27.a")
    shutil.copy2(no_tls, bin_dir / "libs/mingw_no_tls.o")
    shutil.copy2(HERE / "smoke_pip.py", bin_dir)
    shutil.copy2(HERE / "smoke.py", bin_dir)
    with ZipFile(bin_dir / "python27.zip", "w", compression=ZIP_DEFLATED) as archive:
        for file in sorted(library.rglob("*")):
            relative = file.relative_to(library)
            if not file.is_file() or file.suffix in (".pyc", ".pyo") or "__pycache__" in relative.parts:
                continue
            if not args.test_modules and "test" in relative.parts:
                continue
            if args.tcltk and not args.test_modules and relative.parts[0] == "lib-tk":
                relative = relative.relative_to("lib-tk")
            data = None
            if file.suffix == ".whl" and relative.parts[0] == "ensurepip":
                data = patch_bundled_wheel(file, launchers)
            if args.test_modules:
                # Tests and fixtures use real paths relative to __file__.
                destination = package_lib / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                if data is None:
                    shutil.copy2(file, destination)
                else:
                    destination.write_bytes(data)
            elif data is None:
                archive.write(file, relative.as_posix())
            else:
                archive.writestr(relative.as_posix(), data)
    print("Built " + str(bin_dir / "python.exe"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--toolchain", type=Path, required=True,
                        help="bin directory of an i686 MinGW-w64/MSVCRT toolchain")
    parser.add_argument("--output", type=Path, default=PCBUILD / "obj/nt-runtime")
    parser.add_argument("--arch", choices=("i686", "i486"), default="i686",
                        help="minimum processor for the generated code (default i686)")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--bzip2", type=Path, help="path to the bzip2 source directory")
    parser.add_argument("--sqlite3", type=Path, help="path to the SQLite amalgamation directory")
    parser.add_argument("--msi", action="store_true", help="build the Windows Installer extension")
    parser.add_argument("--ctypes", action="store_true", help="build ctypes and its test extension")
    parser.add_argument("--test-modules", action="store_true", help="include the regression test library")
    parser.add_argument("--bsddb", type=Path, help="path to the Berkeley DB 4.7 source directory")
    parser.add_argument("--openssl", type=Path, help="path to a static legacy MinGW OpenSSL build")
    parser.add_argument("--tcltk", type=Path, help="path to a consolidated MinGW Tcl/Tk 8.4 or 8.5 install")
    build(parser.parse_args())
