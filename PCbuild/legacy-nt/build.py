"""Cross-build the CPython startup configuration for NT 4 and Windows 2000."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import shutil
import subprocess
import sys
import xml.etree.ElementTree as ET
from zipfile import ZIP_STORED, ZipFile


HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
PCBUILD = ROOT / "PCbuild"
OUTPUT = PCBUILD / "obj/legacy-nt"
MSBUILD_NS = {"ms": "http://schemas.microsoft.com/developer/msbuild/2003"}

# The NT 4 and Windows 2000 import audits identified these calls. Only the
# first group has an implementation in compat.c.
FALLBACKS = {
    "BCryptGenRandom", "CompareStringOrdinal",
    "ConvertStringSecurityDescriptorToSecurityDescriptorW",
    "CreateSymbolicLinkW", "CreateWaitableTimerExW",
    "GetCurrentThreadStackLimits", "GetFileInformationByHandleEx",
    "GetFinalPathNameByHandleW", "GetSystemTimePreciseAsFileTime",
    "GetTickCount64", "LCMapStringEx", "NeedCurrentDirectoryForExePathW",
    "PathCchCombineEx", "PathCchSkipRoot", "SetThreadStackGuarantee",
    "SetWaitableTimerEx", "_wputenv_s", "wcscpy_s",
}
UNIMPLEMENTED = {
    "AddDllDirectory", "AddVectoredExceptionHandler", "CancelIoEx",
    "CopyFile2", "CreateHardLinkW", "DeleteProcThreadAttributeList",
    "FindFirstVolumeW", "FindNextVolumeW", "FindVolumeClose",
    "GetActiveProcessorCount", "GetErrorMode", "GetLongPathNameW",
    "GetVolumePathNameW", "GetVolumePathNamesForVolumeNameW",
    "InitializeProcThreadAttributeList", "K32GetProcessMemoryInfo",
    "OpenThread", "PssCaptureSnapshot", "PssFreeSnapshot", "PssQuerySnapshot",
    "RegDeleteKeyExW", "RegDeleteTreeW", "RemoveDllDirectory",
    "RemoveVectoredExceptionHandler", "SetFileInformationByHandle",
    "UpdateProcThreadAttribute", "_getwch", "_getwche", "_putwch", "_ungetwch",
    "wcscat_s", "wcsncpy_s",
}


def python_version():
    header = (ROOT / "Include/patchlevel.h").read_text(encoding="utf-8")
    return tuple(re.findall(r"^#define PY_(?:MAJOR|MINOR)_VERSION\s+(\d+)", header, re.M))


def freeze(msbuild, host_python, version, jobs):
    intermediate = OUTPUT / "freeze-obj"
    subprocess.run([
        msbuild, PCBUILD / "_freeze_module.vcxproj", f"/m:{jobs}",
        "/nologo", "/v:minimal", "/p:Configuration=Release", "/p:Platform=x64",
        "/p:PreferredToolArchitecture=x64", "/p:IncludeExternals=false",
        f"/p:Py_IntDir={intermediate}", f"/p:Py_OutDir={OUTPUT / 'freeze-bin'}",
        f'/p:PythonForBuild="{host_python}"',
    ], cwd=ROOT, check=True)
    return intermediate / f"{version}_frozen"


def core_sources():
    project = ET.parse(PCBUILD / "pythoncore.vcxproj")
    for item in project.findall(".//ms:ClCompile[@Include]", MSBUILD_NS):
        source = (PCBUILD / item.attrib["Include"].replace("\\", "/")).resolve()
        if "_Simd" not in source.stem and source.name not in ("mmapmodule.c", "zlibmodule.c"):
            yield source
    yield ROOT / "Modules/unicodedata.c"


def compile_core(target, common, work, jobs):
    objects = work / "obj"
    logs = work / "logs"
    objects.mkdir(exist_ok=True)
    logs.mkdir(exist_ok=True)
    per_source = {
        "getpath.c": ["-DPREFIX=NULL", "-DEXEC_PREFIX=NULL", "-DVERSION=NULL",
                      '-DVPATH=""', '-DPLATLIBDIR="DLLs"'],
        "sysmodule.c": ['-DVPATH=""'],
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


def import_redirects(nm, response, work):
    undefined = subprocess.check_output([nm, "--undefined-only", f"@{response}"], text=True)
    assembly = []
    traps = set()
    for symbol in sorted(set(re.findall(r"^\s+U (\S+)$", undefined, re.M))):
        is_import = symbol.startswith("__imp_")
        decorated = symbol.removeprefix("__imp_").removeprefix("_")
        name = decorated.partition("@")[0]
        if name in FALLBACKS:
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


def package_stdlib(destination):
    lib = ROOT / "Lib"
    with ZipFile(destination, "w", compression=ZIP_STORED) as archive:
        for source in sorted(lib.rglob("*.py")):
            path = source.relative_to(lib)
            if "test" not in path.parts and "tests" not in path.parts:
                archive.write(source, path.as_posix())


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--llvm-bin", type=Path, required=True,
                        help="directory containing clang.exe, ld.lld.exe and llvm-nm.exe")
    parser.add_argument("--sysroot", type=Path, required=True,
                        help="i686 MinGW-w64 MSVCRT sysroot")
    parser.add_argument("--msbuild", type=Path, required=True,
                        help="MSBuild.exe with the x64 Visual C++ toolchain")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")

    llvm = args.llvm_bin.resolve()
    clang = llvm / "clang.exe"
    nm = llvm / "llvm-nm.exe"
    sysroot = args.sysroot.resolve()
    msbuild = args.msbuild.resolve()
    for path in (clang, llvm / "ld.lld.exe", nm, msbuild):
        if not path.is_file():
            parser.error(f"tool not found: {path}")
    if not (sysroot / "i686-w64-mingw32").is_dir():
        parser.error(f"expected an i686 MinGW-w64 sysroot: {sysroot}")

    major, minor = python_version()
    version = major + minor
    frozen = freeze(msbuild, sys.executable, version, args.jobs)
    work = OUTPUT / "cross"
    work.mkdir(parents=True, exist_ok=True)
    package = OUTPUT / "bin"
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
            "PC", "Include", "Include/internal", "Python", "Modules/_hacl",
            "Modules/_hacl/include",
        )),
        f"-I{frozen}", f"-I{frozen / 'Python'}",
    ]
    response = compile_core(
        target, [*common, "-DPy_BUILD_CORE", "-DPy_BUILD_CORE_BUILTIN", "-D_USRDLL"],
        work, args.jobs,
    )
    redirects, stubs = import_redirects(nm, response, work)
    link = [
        f"--ld-path={llvm / 'ld.lld.exe'}", "--rtlib=libgcc", "-static-libgcc",
        "-Wl,--major-os-version,4,--minor-os-version,0",
        "-Wl,--major-subsystem-version,4,--minor-subsystem-version,0",
    ]
    import_library = work / f"libpython{version}.dll.a"
    subprocess.run([
        *target, *link, "-shared", "-o", package / f"python{version}.dll",
        f"@{response}", redirects, stubs, HERE / "compat.c",
        f"-Wl,--out-implib,{import_library}",
        "-lversion", "-lws2_32", "-lshlwapi", "-ladvapi32",
    ], check=True)
    subprocess.run([
        *target, *link, *common, "-municode", ROOT / "Programs/python.c",
        import_library, "-o", package / "python.exe",
    ], check=True)
    package_stdlib(package / f"python{version}.zip")
    shutil.copyfile(HERE / "smoke.py", package / "smoke.py")
    print(f"Legacy NT startup build: {package}")


if __name__ == "__main__":
    main()
