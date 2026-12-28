"""Cross-build CPython for Windows NT and Windows 95/98 on x86_32."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET

from build_pip import patch_pip_wheel


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
WINDOWS = ROOT / "Platforms/Windows"
OUTPUT = ROOT / "PCbuild/obj/nt-runtime"
MSBUILD_NS = {"ms": "http://schemas.microsoft.com/developer/msbuild/2003"}

# The NT 4 and Windows 2000 import audits identified these calls. Only the
# first group has compatibility implementations.
FALLBACKS = {
    "AddDllDirectory", "AddVectoredExceptionHandler", "BCryptGenRandom", "CompareStringOrdinal",
    "ConvertStringSecurityDescriptorToSecurityDescriptorW", "CopyFile2",
    "CreateHardLinkW", "CreateSymbolicLinkW", "CreateWaitableTimerExW", "DeleteProcThreadAttributeList",
    "FindFirstVolumeW", "FindNextVolumeW", "FindVolumeClose",
    "GetActiveProcessorCount", "GetCurrentThreadStackLimits", "GetErrorMode", "GetFileInformationByHandleEx",
    "GetFileSizeEx", "GetLongPathNameW",
    "GetFinalPathNameByHandleW", "GetSystemTimePreciseAsFileTime",
    "GetTickCount64", "GetVolumePathNameW", "GetVolumePathNamesForVolumeNameW",
    "InitializeProcThreadAttributeList", "K32GetPerformanceInfo", "K32GetProcessMemoryInfo",
    "LCMapStringEx",
    "NeedCurrentDirectoryForExePathW", "OpenThread",
    "PathCchCombineEx", "PathCchSkipRoot", "RegDeleteKeyExW", "RegDeleteTreeW",
    "RemoveDllDirectory", "RemoveVectoredExceptionHandler",
    "SetFileInformationByHandle", "SetFilePointerEx", "SetThreadStackGuarantee",
    "SetWaitableTimerEx", "UpdateProcThreadAttribute",
    "_getwch", "_getwche", "_putwch", "_ungetwch", "_wputenv_s",
    "wcscpy_s", "wcsncpy_s",
}
UNIMPLEMENTED = set()
WIN9X_FALLBACKS = {
    "CreateDirectoryW", "CreateEventW", "CreateFileMappingW", "CreateFileW", "DeleteFileW",
    "ExpandEnvironmentStringsW", "FindFirstFileW", "FindNextFileW", "GetCurrentDirectoryW",
    "GetDiskFreeSpaceExW", "GetDriveTypeW", "GetFileAttributesExW", "GetFileAttributesW",
    "GetFullPathNameW", "GetLogicalDriveStringsW", "GetModuleFileNameW", "GetShortPathNameW",
    "GetVersionExW", "MoveFileExW",
    "OpenFileMappingW",
    "RegConnectRegistryW", "RegCreateKeyW", "RegCreateKeyExW", "RegDeleteKeyW",
    "RegDeleteValueW", "RegEnumKeyExW", "RegEnumValueW", "RegOpenKeyExW",
    "RegQueryInfoKeyW", "RegQueryValueExW", "RegSetValueExW",
    "RemoveDirectoryW",
    "SetCurrentDirectoryW", "SetEnvironmentVariableW", "SetFileAttributesW", "SwitchToThread",
    "_wexecv", "_wexecve", "_wfopen", "_wopen", "_wputenv", "_wspawnv", "_wspawnve",
}


def python_version():
    header = (ROOT / "Include/patchlevel.h").read_text(encoding="utf-8")
    return tuple(re.findall(r"^#define PY_(?:MAJOR|MINOR)_VERSION\s+(\d+)", header, re.M))


def freeze(msbuild, host_python, version, jobs):
    intermediate = OUTPUT / "freeze-obj"
    subprocess.run([
        msbuild, WINDOWS / "_freeze_module.vcxproj", f"/m:{jobs}",
        "/nologo", "/v:minimal", "/p:Configuration=Release", "/p:Platform=x64",
        "/p:PreferredToolArchitecture=x64", "/p:IncludeExternals=false",
        f"/p:Py_IntDir={intermediate}", f"/p:Py_OutDir={OUTPUT / 'freeze-bin'}",
        f'/p:PythonForBuild="{host_python}"',
    ], cwd=ROOT, check=True)
    return intermediate / f"{version}_frozen"


def project_sources(name, **properties):
    project = ET.parse(WINDOWS / (name + ".vcxproj"))
    for item in project.findall(".//ms:ClCompile[@Include]", MSBUILD_NS):
        source = item.attrib["Include"].replace("\\", "/")
        for property_name, value in properties.items():
            source = source.replace(f"$({property_name})", str(value))
        yield (WINDOWS / source).resolve()


def core_sources(with_zlib):
    for source in project_sources("pythoncore"):
        if "_Simd" in source.stem:
            continue
        if with_zlib or source.name != "zlibmodule.c":
            yield source
    yield ROOT / "Modules/unicodedata.c"


def compile_core(target, common, work, jobs, zlib_flags):
    objects = work / "obj"
    logs = work / "logs"
    objects.mkdir(exist_ok=True)
    logs.mkdir(exist_ok=True)
    per_source = {
        "dynload_win.c": ['-DPY3_DLLNAME=L"python3"', '-DABI3T_DLLNAME=L"python3t"'],
        "getpath.c": ["-DPREFIX=NULL", "-DEXEC_PREFIX=NULL", "-DVERSION=NULL",
                      '-DVPATH=""', '-DPLATLIBDIR="DLLs"'],
        "sysmodule.c": ['-DVPATH=""'],
        "mmapmodule.c": ["-DDONT_USE_SEH"],
        "posixmodule.c": ["-Dgetpid=_getpid", "-include", "process.h"],
    }
    if zlib_flags:
        per_source["zlibmodule.c"] = zlib_flags
        per_source["config.c"] = ["-D_Py_HAVE_ZLIB"]

    def compile_source(source):
        name = source.relative_to(ROOT).as_posix().replace("/", "_")
        obj = objects / (name + ".o")
        log = logs / (name + ".txt")
        with log.open("wb") as output:
            result = subprocess.run([
                *target, *common, *per_source.get(source.name, []),
                "-c", source, "-o", obj,
            ], stdout=output, stderr=subprocess.STDOUT)
        if result.returncode:
            print(f"Failed to compile {source.relative_to(ROOT)}. See {log}", flush=True)
            return None
        return obj

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        compiled = list(pool.map(compile_source, core_sources(bool(zlib_flags))))
    if None in compiled:
        raise SystemExit("Legacy core compilation failed")
    print(f"Compiled {len(compiled)} core objects", flush=True)
    response = work / "objects.rsp"
    response.write_text(
        "".join(f'"{obj.as_posix()}"\n' for obj in compiled), encoding="utf-8"
    )
    return response


def import_redirects(nm, response, work, fallbacks):
    undefined = subprocess.check_output([nm, "--undefined-only", f"@{response}"], text=True)
    assembly = []
    traps = set()
    for symbol in sorted(set(re.findall(r"^\s+U (\S+)$", undefined, re.M))):
        is_import = symbol.startswith("__imp_")
        decorated = symbol.removeprefix("__imp_").removeprefix("_")
        name = decorated.partition("@")[0]
        if name in fallbacks:
            implementation = f"_legacy_{decorated}"
        elif name in UNIMPLEMENTED:
            traps.add(name)
            implementation = f"_legacy_{name}"
        else:
            continue

        # MinGW may call through an import pointer or a direct jump thunk.
        if is_import:
            assembly.extend((".data", ".p2align 2", f'.globl "{symbol}"',
                             f'"{symbol}":', f'  .long "{implementation}"'))
        else:
            assembly.extend((".text", f'.globl "{symbol}"', f'"{symbol}":',
                             f'  jmp "{implementation}"'))

    redirects = work / "imports.s"
    redirects.write_text("\n".join(assembly) + "\n", encoding="ascii")
    stubs = work / "unavailable.c"
    stubs.write_text(
        "__declspec(noreturn) void legacy_unavailable(const char *);\n"
        + "".join(f'__declspec(noreturn) void legacy_{name}(void) '
                  f'{{ legacy_unavailable("{name}"); }}\n' for name in sorted(traps)),
        encoding="ascii",
    )
    return redirects, stubs


def zlib_configuration(source, work):
    headers = work / "zlib-headers"
    headers.mkdir(exist_ok=True)
    for name in ("zlib.h", "zconf.h"):
        template = (source / (name + ".in")).read_text(encoding="utf-8")
        (headers / name).write_text(
            template.replace("@ZLIB_SYMBOL_PREFIX@", ""), encoding="utf-8"
        )
    shutil.copyfile(source / "zlib_name_mangling.h.empty",
                    headers / "zlib_name_mangling.h")
    return [
        f"-I{headers}", f"-I{source}", "-DZLIB_COMPAT",
        "-DDISABLE_RUNTIME_CPU_DETECTION", "-DHAVE_BUILTIN_CTZ",
        "-DHAVE_BUILTIN_ASSUME_ALIGNED",
    ]


def build_zlib(target, source, work, flags):
    project = ET.parse(WINDOWS / "zlib-ng.vcxproj")
    objects = []
    for group in project.findall("ms:ItemGroup", MSBUILD_NS):
        if "Condition" in group.attrib:
            continue
        for item in group.findall("ms:ClCompile[@Include]", MSBUILD_NS):
            path = item.attrib["Include"].removeprefix("$(zlibNgDir)\\")
            file = source / path
            if file.name in ("cpu_features.c", "functable.c"):
                continue  # This configuration uses the generic routines directly.
            obj = work / f"zlib-{file.stem}.o"
            subprocess.run([*target, *flags, "-O2", "-c", file, "-o", obj],
                           check=True)
            objects.append(obj)
    return objects


def build_libffi(target, source, work):
    headers = work / "libffi"
    headers.mkdir(exist_ok=True)
    template = (source / "include/ffi.h.in").read_text(encoding="utf-8")
    for key, value in {
        "VERSION": "3.4.4",
        "TARGET": "X86_WIN32",
        "HAVE_LONG_DOUBLE": "1",
        "FFI_EXEC_TRAMPOLINE_TABLE": "0",
    }.items():
        template = template.replace(f"@{key}@", value)
    (headers / "ffi.h").write_text(template, encoding="utf-8")
    shutil.copyfile(HERE / "libffi_config.h", headers / "fficonfig.h")
    includes = [f"-I{headers}", f"-I{source / 'src/x86'}", f"-I{source / 'include'}"]
    objects = []
    for name in (
        "src/prep_cif.c", "src/types.c", "src/closures.c", "src/tramp.c",
        "src/x86/ffi.c", "src/x86/sysv.S",
    ):
        obj = headers / (Path(name).stem + ".o")
        subprocess.run([
            *target, "-O2", "-DFFI_BUILDING", "-DFFI_STATIC_BUILD",
            *includes, "-c", source / name, "-o", obj,
        ], check=True)
        objects.append(obj)
    return includes, objects


def build_stable_abi(clang, linker, version, package, work):
    objects = []
    for source in (WINDOWS / "python3dll.c", HERE / "abi_forwarder_reloc.c"):
        obj = work / (source.stem + ".obj")
        # The generated export pragmas use MSVC's COFF directive syntax.
        subprocess.run([
            clang, "--target=i686-pc-windows-msvc", "-ffreestanding",
            f'-DPYTHON_DLL_NAME="python{version}"', "-c", source, "-o", obj,
        ], check=True)
        objects.append(obj)
    for name in ("python3", "python3t"):
        subprocess.run([
            linker, "/machine:x86", "/dll", "/noentry", "/nodefaultlib",
            "/osversion:4.0", "/subsystem:windows,4.0", "/include:_legacy_abi_anchor",
            f"/out:{package / (name + '.dll')}", f"/implib:{work / (name + '.lib')}",
            *objects,
        ], check=True)


def build_test_extensions(target, link, common, import_library, package, work, win9x):
    tls = [HERE / "win9x_no_image_tls.c"] if win9x else []
    abi3 = work / "python3.lib"
    abi3t = work / "python3t.lib"
    for name, libraries in (
        ("_testbuffer", [import_library]),
        ("_testcapi", [import_library]),
        ("_testclinic", [import_library]),
        ("_testclinic_limited", [abi3]),
        ("_testconsole", [import_library]),
        ("_testimportmultiple", [abi3]),
        ("_testinternalcapi", [import_library]),
        ("_testlimitedcapi", [abi3, import_library]),
        ("_testmultiphase", [import_library]),
        ("_testsinglephase", [import_library]),
        ("xxlimited", [abi3t]),
        ("xxlimited_35", [abi3]),
        ("xxlimited_3_13", [abi3]),
    ):
        flags = ["-DPy_BUILD_CORE_MODULE"] if name == "_testcapi" else []
        subprocess.run([
            *target, *link, *common, *flags, "-shared", *project_sources(name), *tls,
            *libraries, "-o", package / (name + ".pyd"),
        ], check=True)
        # Embedding tests override platlibdir. Like PCbuild, keep their
        # extensions beside the executable, independent of that setting.
        (package / "DLLs" / (name + ".pyd")).unlink(missing_ok=True)
    subprocess.run([
        *target, *link, *common, *project_sources("_testembed"),
        import_library, "-o", package / "_testembed.exe",
    ], check=True)


def build_extensions(target, link, common, import_library, package, work,
                     win9x, externals, universal=False):
    dlls = package / "DLLs"
    dlls.mkdir(exist_ok=True)
    modules = {
        "_asyncio": [],
        "_multiprocessing": ["-lws2_32"],
        "_overlapped": ["-lws2_32"],
        "_queue": [],
        "_socket": ["-lws2_32", "-D__USE_MINGW_ANSI_STDIO=0"],
        "_uuid": ["-lrpcrt4"],
        "_zoneinfo": [],
        "select": ["-lws2_32"],
        "pyexpat": ["-DXML_STATIC", f"-I{ROOT / 'Modules/expat'}"],
        "_elementtree": ["-DXML_STATIC", f"-I{ROOT / 'Modules/expat'}"],
        "winsound": ["-lwinmm", "-luser32"],
    }
    properties = {}
    extra_sources = {}
    bzip2_source = externals.get("bzip2")
    if bzip2_source is not None:
        properties["bz2Dir"] = bzip2_source
        modules["_bz2"] = [f"-I{bzip2_source}", "-D_FILE_OFFSET_BITS=64"]
    zstd_source = externals.get("zstd")
    if zstd_source is not None:
        properties["zstdDir"] = zstd_source.as_posix() + "/"
        modules["_zstd"] = [
            "-DZSTD_DISABLE_ASM",
            *(f"-I{zstd_source / 'lib' / directory}"
              for directory in ("", "common", "compress", "decompress", "dictBuilder")),
        ]
        if universal:
            # Resolve Vista condition variables at runtime. On older kernels,
            # report the same parameter bounds as a single-threaded build.
            source = zstd_source / "lib/compress/zstd_compress.c"
            text = source.read_text(encoding="utf-8")
            for old, new in (
                ("ZSTD_bounds ZSTD_cParam_getBounds(ZSTD_cParameter param)\n{",
                 "ZSTD_bounds ZSTD_cParam_getBounds(ZSTD_cParameter param)\n{\n"
                 "    if (legacy_zstd_worker_parameter(param) && !legacy_zstd_threads()) {\n"
                 "        ZSTD_bounds bounds = {0, 0, 0};\n"
                 "        return bounds;\n    }"),
                ("size_t ZSTD_CCtxParams_setParameter(ZSTD_CCtx_params* CCtxParams,\n"
                 "                                    ZSTD_cParameter param, int value)\n{",
                 "size_t ZSTD_CCtxParams_setParameter(ZSTD_CCtx_params* CCtxParams,\n"
                 "                                    ZSTD_cParameter param, int value)\n{\n"
                 "    RETURN_ERROR_IF(value != 0 && legacy_zstd_worker_parameter(param)\n"
                 "                    && !legacy_zstd_threads(), parameter_unsupported,\n"
                 '                    "Windows condition variables are unavailable");'),
            ):
                if text.count(old) != 1:
                    raise ValueError("Zstandard parameter function not found")
                text = text.replace(old, new)
            generated = work / "zstd-compress-universal.c"
            generated.write_text(text, encoding="utf-8")
            extra_sources["_zstd"] = [generated]
            modules["_zstd"].extend([
                "-DZSTD_MULTITHREAD=1", "-include", HERE / "zstd_universal.h",
            ])
    xz_source = externals.get("xz")
    if xz_source is not None:
        headers = work / "xz-headers"
        headers.mkdir(exist_ok=True)
        shutil.copyfile(HERE / "lzma_config.h", headers / "config.h")
        extra_sources["_lzma"] = list(project_sources(
            "liblzma", lzmaDir=xz_source.as_posix() + "/"
        ))
        modules["_lzma"] = [
            "-DHAVE_CONFIG_H", "-DLZMA_API_STATIC", "-D_FILE_OFFSET_BITS=64",
            "-D__USE_MINGW_ANSI_STDIO=0",
            f"-I{headers}", f"-I{xz_source}", f"-I{xz_source / 'src/common'}",
            *(f"-I{xz_source / 'src/liblzma' / directory}" for directory in (
                "api", "common", "check", "delta", "lz", "lzma", "rangecoder", "simple",
            )),
        ]
    mpdecimal_source = externals.get("mpdecimal")
    if mpdecimal_source is not None:
        headers = work / "mpdecimal-headers"
        headers.mkdir(exist_ok=True)
        (headers / "mpdecimal.h").write_text(
            '#include "mpdecimal32vc.h"\n', encoding="ascii"
        )
        properties["mpdecimalDir"] = mpdecimal_source
        modules["_decimal"] = [
            "-DBUILD_LIBMPDEC", "-DCONFIG_32", "-DANSI", "-D__USE_MINGW_ANSI_STDIO=0",
            f"-I{headers}", f"-I{mpdecimal_source / 'libmpdec'}",
        ]
    tls = [HERE / "win9x_no_image_tls.c"] if win9x else []
    sqlite_source = externals.get("sqlite")
    if sqlite_source is not None:
        sqlite_import = work / "libsqlite3.dll.a"
        sqlite_flags = []
        sqlite_amalgamation = sqlite_source / "sqlite3.c"
        if universal:
            # Keep both Windows backends. Older kernels need seek-based I/O
            # and must not advertise the NT-only WAL/mmap file methods.
            text = sqlite_amalgamation.read_text(encoding="utf-8")
            for name in ("winIoMethod", "winIoNolockMethod"):
                old = f"static const sqlite3_io_methods {name} = {{"
                if text.count(old) != 1:
                    raise ValueError(f"SQLite I/O table not found: {name}")
                text = text.replace(old, old.replace("const ", ""))
            old = "SQLITE_API int sqlite3_os_init(void){\n  static sqlite3_vfs winVfs = {"
            if text.count(old) != 1:
                raise ValueError("SQLite Windows VFS initialization not found")
            text = text.replace(old,
                "SQLITE_API int sqlite3_os_init(void){\n"
                "  if( !osIsNT() ){\n"
                "    winIoMethod.iVersion = winIoNolockMethod.iVersion = 1;\n"
                "  }\n  static sqlite3_vfs winVfs = {")
            sqlite_amalgamation = work / "sqlite3-universal.c"
            sqlite_amalgamation.write_text(text, encoding="utf-8")
            sqlite_flags = ["-DSQLITE_OS_WINNT=1", "-DSQLITE_WIN32_GETVERSIONEX=1",
                            "-DSQLITE_LEGACY_UNIVERSAL", "-include", HERE / "sqlite_win9x.h"]
        elif win9x:
            sqlite_flags = [
                "-DSQLITE_OS_WINNT=0", "-DSQLITE_WIN32_NO_OVERLAPPED",
                "-DSQLITE_OMIT_WAL", "-DSQLITE_MAX_MMAP_SIZE=0",
                "-include", HERE / "sqlite_win9x.h",
            ]
        subprocess.run([
            *target, *link, "-O2", "-shared", "-DSQLITE_API=__declspec(dllexport)",
            *("-DSQLITE_" + option for option in (
                "ENABLE_MATH_FUNCTIONS", "ENABLE_FTS4", "ENABLE_FTS5",
                "ENABLE_PERCENTILE", "ENABLE_RTREE", "OMIT_AUTOINIT",
            )),
            *sqlite_flags, *tls, sqlite_amalgamation,
            f"-Wl,--out-implib,{sqlite_import}", "-o", dlls / "sqlite3.dll",
        ], check=True)
        modules["_sqlite3"] = [
            f"-I{sqlite_source}", "-DPY_SQLITE_HAVE_SERIALIZE",
            "-DPY_SQLITE_ENABLE_LOAD_EXTENSION", sqlite_import,
        ]
    libffi_source = externals.get("libffi")
    if libffi_source is not None:
        includes, extra_sources["_ctypes"] = build_libffi(target, libffi_source, work)
        modules["_ctypes"] = [
            *includes, "-D__USE_MINGW_ANSI_STDIO=0", "-DFFI_STATIC_BUILD",
            "-DUSING_MALLOC_CLOSURE_DOT_C=1", "-DHAVE_FFI_PREP_CLOSURE_LOC=1",
            "-lole32", "-loleaut32", "-luuid",
        ]
        extra_sources["_ctypes_test"] = [HERE / "ctypes_test_tls.c", HERE / "ctypes_test.def"]
        if not win9x:
            extra_sources["_ctypes_test"].append(HERE / "win9x_no_image_tls.c")
        # Match the undecorated stdcall exports expected by the test DLL's callers.
        modules["_ctypes_test"] = ["-femulated-tls", "-Wl,--kill-at", "-loleaut32"]
    openssl = externals.get("openssl")
    if openssl is not None:
        crypto = openssl / "lib/libcrypto.dll.a"
        ssl = openssl / "lib/libssl.dll.a"
        modules["_hashlib"] = [f"-I{openssl / 'include'}", crypto]
        modules["_ssl"] = [f"-I{openssl / 'include'}", ssl, crypto, "-lws2_32"]
        for name in ("libcrypto-3.dll", "libssl-3.dll"):
            shutil.copy2(openssl / "bin" / name, dlls)
    tcltk = externals.get("tcltk")
    if tcltk is not None:
        modules["_tkinter"] = [
            "-DWITH_APPINIT", f"-I{tcltk / 'include'}", tcltk / "lib/libtk85.dll.a",
            tcltk / "lib/libtcl85.dll.a",
        ]
        for name in ("tcl85.dll", "tk85.dll"):
            shutil.copy2(tcltk / "bin" / name, dlls)
        for name in ("tcl8.5", "tk8.5"):
            shutil.copytree(tcltk / "lib" / name, package / "lib" / name,
                            dirs_exist_ok=True)
    for name, flags in modules.items():
        sources = list(project_sources(name, **properties))
        if name == "_zstd" and universal:
            sources = [source for source in sources if source.name != "zstd_compress.c"]
        subprocess.run([
            *target, *link, *common, "-shared", *sources,
            *extra_sources.get(name, ()), *tls, import_library, *flags,
            "-o", dlls / (name + ".pyd"),
        ], check=True)
    if not win9x or universal:
        wmi_tls = []
        if win9x:
            obj = work / "wmi-no-image-tls.o"
            subprocess.run([*target, *common, "-c", *tls, "-o", obj], check=True)
            wmi_tls = [obj]
        cpp_flags = ["-std=c++17", "-fno-exceptions", "-fno-rtti",
                     *(flag for flag in common if flag != "-std=c11")]
        subprocess.run([
            *target, *link, *cpp_flags, "-shared", *project_sources("_wmi"),
            *wmi_tls, import_library, "-lole32", "-loleaut32", "-lwbemuuid", "-ladvapi32",
            "-o", dlls / "_wmi.pyd",
        ], check=True)

def package_stdlib(package, include_tests, venv_launchers=(), pip_launchers=()):
    def ignore(directory, names):
        ignored = {name for name in names
                   if name == "__pycache__" or name.endswith((".pyc", ".pyo", ".exe", ".pdb"))}
        if not include_tests:
            ignored.update(name for name in names if name in ("test", "tests"))
        return ignored

    shutil.copytree(ROOT / "Lib", package / "Lib", dirs_exist_ok=True, ignore=ignore)

    lib = package / "Lib"
    for wheel in sorted((lib / "ensurepip" / "_bundled").glob("pip-*.whl")):
        wheel.write_bytes(patch_pip_wheel(wheel, pip_launchers))
    for launcher in venv_launchers:
        shutil.copyfile(launcher, lib / "venv" / "scripts" / "nt" / launcher.name)


def build_launchers(target, link, common, launcher_flags, work, win9x, *, script=False,
                    resources=()):
    directory = work / ("script-launchers" if script else "venv-launchers")
    directory.mkdir(exist_ok=True)
    platform_sources = [HERE / "win9x.c"] if win9x else []
    if win9x:
        launcher_flags = [*launcher_flags, "-D_Py_LEGACY_LAUNCHER"]
    launchers = []
    for windowed in (False, True):
        flags = ["-mwindows", "-D_WINDOWS", '-DEXENAME=L"pythonw.exe"'] if windowed else []
        name = "venvwlauncher.exe" if windowed else "venvlauncher.exe"
        if script:
            flags += ["-D_Py_LEGACY_SCRIPT_LAUNCHER", "-Wl,--strip-all"]
            name = "w32.exe" if windowed else "t32.exe"
        launcher = directory / name
        subprocess.run([
            *target, *link, *common, *launcher_flags, *flags,
            "-ffunction-sections", "-Wl,--gc-sections",
            WINDOWS / "venvlauncher.c", *platform_sources,
            "-lshlwapi", *resources, "-o", launcher,
        ], check=True)
        launchers.append(launcher)
    return launchers


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--llvm-bin", type=Path, required=True,
                        help="directory containing Clang, LLD and llvm-nm")
    parser.add_argument("--sysroot", type=Path, required=True,
                        help="i686 MinGW-w64 MSVCRT sysroot")
    parser.add_argument("--msbuild", type=Path, required=True,
                        help="MSBuild.exe with the x64 Visual C++ toolchain")
    parser.add_argument("--jobs", type=int, default=4)
    profiles = parser.add_mutually_exclusive_group()
    profiles.add_argument("--universal", action="store_true",
                          help="one runtime for Windows 95/98 and NT 4 or later (default)")
    profiles.add_argument("--nt-only", action="store_true",
                          help="build the NT-only diagnostic configuration")
    profiles.add_argument("--win9x", action="store_true",
                          help="build the Win9x-only diagnostic configuration")
    parser.add_argument("--test-modules", "--test-limited-api", action="store_true",
                        help="include CPython's native test modules and embedding executable")
    parser.add_argument("--zlib-ng", type=Path,
                        help="zlib-ng source tree for built-in zlib")
    parser.add_argument("--bzip2", type=Path, help="bzip2 source tree for the _bz2 extension")
    parser.add_argument("--zstd", type=Path, help="Zstandard source tree for the _zstd extension")
    parser.add_argument("--xz", type=Path, help="XZ source tree for the _lzma extension")
    parser.add_argument("--mpdecimal", type=Path,
                        help="mpdecimal source tree for the _decimal extension")
    parser.add_argument("--sqlite", type=Path, help="SQLite amalgamation for the _sqlite3 extension")
    parser.add_argument("--libffi", type=Path,
                        help="libffi 3.4.4 source tree for _ctypes and _ctypes_test")
    parser.add_argument("--openssl", type=Path,
                        help="OpenSSL prefix produced by build_openssl.py for _ssl and _hashlib")
    parser.add_argument("--tcltk", type=Path,
                        help="Tcl/Tk prefix produced by build_tcltk.py for _tkinter")
    args = parser.parse_args()
    args.universal = args.universal or not (args.nt_only or args.win9x)
    include_win9x = args.win9x or args.universal
    if args.jobs < 1:
        parser.error("--jobs must be positive")

    llvm = args.llvm_bin.resolve()
    clang = llvm / "clang.exe"
    lld_link = llvm / "lld-link.exe"
    nm = llvm / "llvm-nm.exe"
    objcopy = llvm / "llvm-objcopy.exe"
    sysroot = args.sysroot.resolve()
    windres = sysroot / "bin/windres.exe"
    msbuild = args.msbuild.resolve()
    required_tools = (clang, llvm / "ld.lld.exe", lld_link, nm, windres, msbuild)
    if include_win9x:
        required_tools += (objcopy,)
    for path in required_tools:
        if not path.is_file():
            parser.error(f"tool not found: {path}")
    if not (sysroot / "i686-w64-mingw32").is_dir():
        parser.error(f"expected an i686 MinGW-w64 sysroot: {sysroot}")
    externals = {}
    for name, header in (
        ("zlib_ng", "zlib.h.in"),
        ("bzip2", "bzlib.h"),
        ("zstd", "lib/zstd.h"),
        ("xz", "windows/config.h"),
        ("mpdecimal", "libmpdec/mpdecimal32vc.h"),
        ("sqlite", "sqlite3.c"),
        ("libffi", "include/ffi.h.in"),
    ):
        path = getattr(args, name)
        if path is not None:
            path = path.resolve()
            if not (path / header).is_file():
                parser.error(f"missing {header} in --{name.replace('_', '-')} source tree: {path}")
            externals[name] = path
    if args.openssl is not None:
        openssl = args.openssl.resolve()
        for path in (
            "include/openssl/ssl.h", "include/openssl/configuration.h",
            "bin/libcrypto-3.dll", "bin/libssl-3.dll",
            "lib/libcrypto.dll.a", "lib/libssl.dll.a",
        ):
            if not (openssl / path).is_file():
                parser.error(f"missing {path} in --openssl prefix: {openssl}")
        externals["openssl"] = openssl
    if args.tcltk is not None:
        tcltk = args.tcltk.resolve()
        for path in (
            "include/tcl.h", "include/tk.h", "bin/tcl85.dll", "bin/tk85.dll",
            "lib/libtcl85.dll.a", "lib/libtk85.dll.a",
            "lib/tcl8.5/init.tcl", "lib/tk8.5/tk.tcl",
        ):
            if not (tcltk / path).is_file():
                parser.error(f"missing {path} in --tcltk prefix: {tcltk}")
        externals["tcltk"] = tcltk
    zlib_source = externals.get("zlib_ng")

    major, minor = python_version()
    version = major + minor
    frozen = freeze(msbuild, sys.executable, version, args.jobs)
    work = OUTPUT / ("cross-universal" if args.universal else
                     "cross-win9x" if args.win9x else "cross")
    work.mkdir(parents=True, exist_ok=True)
    package = OUTPUT / ("bin-universal" if args.universal else
                        "bin-win9x" if args.win9x else "bin")
    package.mkdir(exist_ok=True)
    target = [
        clang, "--target=i686-w64-windows-gnu", f"--sysroot={sysroot.as_posix()}",
        "-march=i686", "-mno-sse", "-mno-sse2", "-ffp-contract=off",
    ]
    common = [
        "-std=c11", "-O1", "-fms-extensions", "-DNDEBUG", "-DWIN32",
        "-D_WIN32_WINNT=0x0A00", "-DWINVER=0x0A00", "-DNTDDI_VERSION=0x0A000000",
        "-DPy_WINVER=0x0400", "-DPy_NTDDI=0x04000600", "-D_USE_32BIT_TIME_T",
        "-D_Py_LEGACY_WINDOWS", "-D_PY_EMULATED_WIN_CV=1",
        f'-DMS_DLL_ID="{major}.{minor}"', '-DPYD_PLATFORM_TAG="win32"',
        *(f"-I{ROOT / directory}" for directory in (
            "Platforms/Windows", "Include", "Include/internal", "Python", "Modules/_hacl",
            "Modules/_hacl/include",
        )),
        f"-I{frozen}", f"-I{frozen / 'Python'}",
    ]
    compat = [HERE / name for name in ("compat.c", "conio.c", "fma.c", "tan.c")]
    compat_flags = ["-D_Py_LEGACY_UNIVERSAL"]
    launcher_flags = ["-municode"]
    if include_win9x:
        compat_flags.append("-D_Py_LEGACY_WIN9X")
        common.extend(["-femulated-tls", f"-I{HERE}"])
        compat.extend([HERE / "win9x.c", HERE / "win9x_no_image_tls.c",
                       HERE / "win9x_registry.c", HERE / "win9x_utime.c"])
        launcher_flags = []
        utime_object = work / "win9x_utime_dos.o"
        subprocess.run([
            clang, "--target=i386-unknown-linux-gnu", "-c", HERE / "win9x_utime.s",
            "-o", utime_object,
        ], check=True)
        subprocess.run([
            objcopy, "-O", "binary", "--only-section=.text", utime_object,
            package / "PYUTIME.COM",
        ], check=True)
    common.extend(compat_flags)
    zlib_flags = zlib_configuration(zlib_source, work) if zlib_source else []
    response = compile_core(
        target, [*common, "-DPy_BUILD_CORE", "-DPy_BUILD_CORE_BUILTIN", "-D_USRDLL"],
        work, args.jobs, zlib_flags,
    )
    zlib_objects = build_zlib(target, zlib_source, work, zlib_flags) if zlib_source else []
    fallbacks = FALLBACKS | WIN9X_FALLBACKS if include_win9x else FALLBACKS
    redirects, stubs = import_redirects(nm, response, work, fallbacks)
    link = [
        f"--ld-path={llvm / 'ld.lld.exe'}", "--rtlib=libgcc", "-static-libgcc",
        "-Wl,--major-os-version,4,--minor-os-version,0",
        "-Wl,--major-subsystem-version,4,--minor-subsystem-version,0",
    ]
    import_library = work / f"libpython{version}.dll.a"
    subprocess.run([
        *target, *link, "-shared", "-o", package / f"python{version}.dll",
        f"@{response}", redirects, stubs, *compat_flags, *compat, *zlib_objects,
        f"-Wl,--out-implib,{import_library}",
        "-lversion", "-lws2_32", "-lshlwapi", "-ladvapi32",
    ], check=True)
    resource_script = work / "python-manifest.rc"
    resource_script.write_text(
        f'1 24 "{(WINDOWS / "python.manifest").as_posix()}"\n', encoding="utf-8")
    resource = work / "python-manifest.o"
    subprocess.run([windres, "-O", "coff", "-i", resource_script,
                    "-o", resource], check=True)
    resources = [resource]
    subprocess.run([
        *target, *link, *common, *launcher_flags, ROOT / "Programs/python.c",
        import_library, resource, "-o", package / "python.exe",
    ], check=True)
    windowed = ROOT / "Programs/python.c" if include_win9x else WINDOWS / "WinMain.c"
    subprocess.run([
        *target, *link, *common, *launcher_flags, "-mwindows", "-D_WINDOWS",
        windowed, import_library, resource, "-o", package / "pythonw.exe",
    ], check=True)
    venv_launchers = build_launchers(
        target, link, common, launcher_flags, work, include_win9x, resources=resources,
    )
    pip_launchers = build_launchers(
        target, link, common, launcher_flags, work, include_win9x, script=True,
        resources=resources,
    )
    build_extensions(target, link, common, import_library, package, work,
                     include_win9x, externals, args.universal)
    build_stable_abi(clang, lld_link, version, package, work)
    if args.test_modules:
        build_test_extensions(target, link, common, import_library, package,
                              work, include_win9x)
    package_stdlib(package, args.test_modules, venv_launchers, pip_launchers)
    shutil.copyfile(ROOT / "LICENSE", package / "LICENSE.txt")
    shutil.copyfile(HERE / "fma.LICENSE", package / "fma.LICENSE")
    shutil.copyfile(HERE / "smoke.py", package / "smoke.py")
    shutil.copyfile(HERE / "smoke_pip.py", package / "smoke_pip.py")
    print(f"Legacy Windows startup build: {package}")


if __name__ == "__main__":
    main()
