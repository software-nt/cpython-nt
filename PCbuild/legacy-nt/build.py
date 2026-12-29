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
    for name, flags, libraries in extensions:
        objects = compile_sources(name, project_sources(name), flags)
        link(name + ".pyd", [*objects, no_tls, python_lib], ["-shared", *libraries], shared=True)

    library = SOURCE / "Lib"
    # Anchor sys.prefix to this package rather than an installed Python or
    # a source checkout found farther up the executable's directory tree.
    package_lib = bin_dir / "Lib"
    package_lib.mkdir(exist_ok=True)
    shutil.copy2(library / "os.py", package_lib)
    shutil.copy2(SOURCE / "LICENSE", bin_dir / "LICENSE.txt")
    shutil.copy2(HERE / "smoke.py", bin_dir)
    with ZipFile(bin_dir / "python27.zip", "w", compression=ZIP_DEFLATED) as archive:
        for file in sorted(library.rglob("*")):
            relative = file.relative_to(library)
            if not file.is_file() or file.suffix in (".pyc", ".pyo") or "__pycache__" in relative.parts:
                continue
            if not args.test_modules and "test" in relative.parts:
                continue
            if args.test_modules:
                # Tests and fixtures use real paths relative to __file__.
                destination = package_lib / relative
                destination.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(file, destination)
            else:
                archive.write(file, relative.as_posix())
    print("Built " + str(bin_dir / "python.exe"))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--toolchain", type=Path, required=True,
                        help="bin directory of an i686 MinGW-w64/MSVCRT toolchain")
    parser.add_argument("--output", type=Path, default=PCBUILD / "obj/nt-runtime")
    parser.add_argument("--arch", choices=("i686", "i486"), default="i686",
                        help="minimum processor for the generated code (default i686)")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--test-modules", action="store_true", help="include the regression test library")
    build(parser.parse_args())
