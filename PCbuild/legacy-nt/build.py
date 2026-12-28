"""Cross-build CPython for Windows NT and Windows 95/98 on x86_32."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET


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


def core_sources():
    for source in project_sources("pythoncore"):
        if "_Simd" not in source.stem and source.name != "zlibmodule.c":
            yield source
    yield ROOT / "Modules/unicodedata.c"


def compile_core(target, common, work, jobs):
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
        compiled = list(pool.map(compile_source, core_sources()))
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


def build_extensions(target, link, common, import_library, package, work, win9x):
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
    dlls = package / "DLLs"
    dlls.mkdir(exist_ok=True)
    tls = [HERE / "win9x_no_image_tls.c"] if win9x else []
    for name, flags in modules.items():
        subprocess.run([
            *target, *link, *common, "-shared", *project_sources(name),
            *tls, import_library, *flags, "-o", dlls / (name + ".pyd"),
        ], check=True)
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


def package_stdlib(package, include_tests):
    def ignore(directory, names):
        ignored = {name for name in names
                   if name == "__pycache__" or name.endswith((".pyc", ".pyo", ".exe", ".pdb"))}
        if not include_tests:
            ignored.update(name for name in names if name in ("test", "tests"))
        # Third-party packaging and its launchers belong to a separate build step.
        if Path(directory).name == "ensurepip":
            ignored.add("_bundled")
        return ignored

    shutil.copytree(ROOT / "Lib", package / "Lib", dirs_exist_ok=True, ignore=ignore)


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
                          help="build the Win9x diagnostic configuration")
    parser.add_argument("--test-modules", "--test-limited-api", action="store_true",
                        help="include CPython's native test modules and embedding executable")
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
    response = compile_core(
        target, [*common, "-DPy_BUILD_CORE", "-DPy_BUILD_CORE_BUILTIN", "-D_USRDLL"],
        work, args.jobs,
    )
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
        f"@{response}", redirects, stubs, *compat_flags, *compat,
        f"-Wl,--out-implib,{import_library}",
        "-lversion", "-lws2_32", "-lshlwapi", "-ladvapi32",
    ], check=True)
    resource_script = work / "python-manifest.rc"
    resource_script.write_text(
        f'1 24 "{(WINDOWS / "python.manifest").as_posix()}"\n', encoding="utf-8")
    resource = work / "python-manifest.o"
    subprocess.run([windres, "-O", "coff", "-i", resource_script,
                    "-o", resource], check=True)
    subprocess.run([
        *target, *link, *common, *launcher_flags, ROOT / "Programs/python.c",
        import_library, resource, "-o", package / "python.exe",
    ], check=True)
    windowed = ROOT / "Programs/python.c" if include_win9x else WINDOWS / "WinMain.c"
    subprocess.run([
        *target, *link, *common, *launcher_flags, "-mwindows", "-D_WINDOWS",
        windowed, import_library, resource, "-o", package / "pythonw.exe",
    ], check=True)
    build_extensions(target, link, common, import_library, package, work,
                     include_win9x)
    build_stable_abi(clang, lld_link, version, package, work)
    if args.test_modules:
        build_test_extensions(target, link, common, import_library, package,
                              work, include_win9x)
    package_stdlib(package, args.test_modules)
    shutil.copyfile(ROOT / "LICENSE", package / "LICENSE.txt")
    shutil.copyfile(HERE / "fma.LICENSE", package / "fma.LICENSE")
    shutil.copyfile(HERE / "smoke.py", package / "smoke.py")
    print(f"Legacy Windows startup build: {package}")


if __name__ == "__main__":
    main()
