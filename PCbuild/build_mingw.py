"""Build a 32-bit legacy Windows distribution with MinGW-w64/MSVCRT."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path, PureWindowsPath
import re
import shutil
import struct
import subprocess
import xml.etree.ElementTree as ET
from zipfile import ZIP_DEFLATED, ZipFile


PCBUILD = Path(__file__).resolve().parent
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
    "-DNTDDI_VERSION=0x05000400", "-DPy_LEGACY_WINDOWS",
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


def build(args):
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

    def link(name, objects, flags=(), *, shared=False):
        path = bin_dir / name
        response = obj_dir / (name + ".rsp")
        response.write_text("\n".join('"' + obj.as_posix() + '"' for obj in objects),
                            encoding="utf-8")
        run("gcc.exe", [
            *LINK_FLAGS, "-o", path, "@" + str(response), *flags, *arch_libraries,
        ])
        if shared:
            check_image_tls(path)
        return path

    no_tls, = compile_sources("mingw_no_tls", [PCBUILD / "mingw_no_tls.c"])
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
        "pythoncore", project_sources("pythoncore") + [SOURCE / "Modules/getbuildinfo.c"],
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
        ("_testcapi", [], []),
        ("pyexpat", [*expat, "-DPYEXPAT_EXPORTS"], []),
        ("_elementtree", [*expat, "-DUSE_PYEXPAT_CAPI"], []),
        ("_multiprocessing", [], ["-lws2_32"]),
        ("winsound", [], ["-lwinmm"]),
    ]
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
        # Win95 lacks TryEnterCriticalSection. The Win9x file APIs also
        # require SQLite's seek-and-read path for synchronous handles.
        engine = compile_sources(
            "sqlite3", [dependency / "sqlite3.c"],
            ["-include", PCBUILD / "mingw_sqlite.h", "-DSQLITE_OS_WINNT=0",
             "-DSQLITE_OMIT_WAL", "-DSQLITE_MAX_MMAP_SIZE=0",
             "-DSQLITE_WIN32_NO_OVERLAPPED"],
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
        (headers / "windows.h").write_bytes((PCBUILD / "mingw_bsddb.h").read_bytes())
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
        libraries = [dependency / "lib/libtk84.a", dependency / "lib/libtcl84.a"]
        objects = compile_sources("_tkinter", project_sources("_tkinter"),
                                  ["-I" + str(dependency / "include"), "-DWITH_APPINIT"])
        link("_tkinter.pyd", [*objects, no_tls, python_lib, *libraries],
             ["-shared"], shared=True)
        for name in ("tcl84.dll", "tk84.dll"):
            runtime = dependency / "bin" / name
            check_image_tls(runtime)
            shutil.copy2(runtime, bin_dir)
        for package in ("tcl8.4", "tk8.4", "Tix8.4.3"):
            scripts = dependency / "lib" / package
            if package == "Tix8.4.3" and not scripts.is_dir():
                continue
            for runtime in scripts.rglob("*.dll"):
                check_image_tls(runtime)
            shutil.copytree(scripts, output / "lib" / package, dirs_exist_ok=True)

    library = SOURCE / "Lib"
    with ZipFile(bin_dir / "python27.zip", "w", compression=ZIP_DEFLATED) as archive:
        for file in sorted(library.rglob("*")):
            relative = file.relative_to(library)
            if file.is_file() and "test" not in relative.parts and file.suffix not in (".pyc", ".pyo"):
                if args.tcltk and relative.parts[0] == "lib-tk":
                    relative = relative.relative_to("lib-tk")
                archive.write(file, relative.as_posix())
    print("Built " + str(bin_dir / "python.exe"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--toolchain", type=Path, required=True,
                        help="bin directory of an i686 MinGW-w64/MSVCRT toolchain")
    parser.add_argument("--output", type=Path, default=PCBUILD / "obj/legacy-mingw")
    parser.add_argument("--arch", choices=("i686", "i486"), default="i686",
                        help="minimum processor for the generated code (default i686)")
    parser.add_argument("--jobs", type=int, default=8)
    parser.add_argument("--bzip2", type=Path, help="path to the bzip2 source directory")
    parser.add_argument("--sqlite3", type=Path, help="path to the SQLite amalgamation directory")
    parser.add_argument("--msi", action="store_true", help="build the Windows Installer extension")
    parser.add_argument("--ctypes", action="store_true", help="build ctypes and its test extension")
    parser.add_argument("--bsddb", type=Path, help="path to the Berkeley DB 4.7 source directory")
    parser.add_argument("--openssl", type=Path, help="path to a static legacy MinGW OpenSSL build")
    parser.add_argument("--tcltk", type=Path, help="path to a legacy MinGW Tcl/Tk 8.4 install")
    build(parser.parse_args())
