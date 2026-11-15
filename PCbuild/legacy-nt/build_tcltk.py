"""Cross-build Tcl/Tk 8.5.19 for the legacy Windows CPython package."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import mkdtemp

from build import HERE, OUTPUT


WINDOWS_IMPORTS = {
    "tclWin32Dll.c", "tclWinInit.c", "tclWinNotify.c",
    "tkWinDialog.c", "tkWinMenu.c", "tkWinSend.c", "tkWinX.c",
}


def project_sources(source, groups, directories):
    makefile = (source / "win/Makefile.in").read_text(encoding="utf-8")
    makefile = makefile.replace("\\\n", " ")
    for group in groups:
        assignment = re.search(rf"^{group}\s*=([^\n]*)", makefile, re.M)[1]
        for name in re.findall(r"(\w+)\.\$(?:\(OBJEXT\)|\{OBJEXT\})", assignment):
            yield next(path / (name + ".c") for path in directories
                       if (path / (name + ".c")).is_file())


def build_library(target, work, name, sources, includes, flags, libraries, jobs,
                  resources=()):
    intermediate = work / name
    intermediate.mkdir()
    includes = [f"-I{path}" for path in includes]

    def compile_file(source):
        obj = intermediate / (source.stem + ".o")
        log = intermediate / (source.stem + ".log")
        compat = []
        if source.name in WINDOWS_IMPORTS:
            compat = ["-DLEGACY_TCLTK_IMPORTS"]
            if name == "tcl85":
                compat.extend(["-include", HERE / "tcltk_compat.h"])
        elif source.name == "tcltk_compat.c":
            compat = ["-DLEGACY_TCLTK_IMPLEMENTATION"]
        elif source.name == "tclPkgConfig.c":
            compat = [
                f'-DCFG_{kind}_{key}="{path}"'
                for kind in ("INSTALL", "RUNTIME")
                for key, path in (
                    ("LIBDIR", "lib"), ("BINDIR", "bin"), ("SCRDIR", "lib/tcl8.5"),
                    ("INCDIR", "include"), ("DOCDIR", "doc"),
                )
            ] + ['-DTCL_CFGVAL_ENCODING="utf-8"']
        with log.open("wb") as output:
            result = subprocess.run([
                *target, *includes, *flags, *compat, "-c", source, "-o", obj,
            ], stdout=output, stderr=subprocess.STDOUT)
        if result.returncode:
            raise SystemExit(f"Could not compile {source}. See {log}")
        return obj

    with ThreadPoolExecutor(max_workers=jobs) as pool:
        objects = list(pool.map(compile_file, sources))
    response = intermediate / "link.rsp"
    response.write_text(
        "".join(f'"{path.as_posix()}"\n' for path in (*objects, *resources)),
        encoding="utf-8",
    )
    prefix = work / "prefix"
    library = prefix / "lib" / ("lib" + name + ".dll.a")
    subprocess.run([
        *target, "-shared", "-static-libgcc", "@" + str(response),
        "-Wl,--major-os-version,4,--minor-os-version,0",
        "-Wl,--major-subsystem-version,4,--minor-subsystem-version,0",
        f"-Wl,--out-implib,{library}", "-o", prefix / "bin" / (name + ".dll"),
        *libraries,
    ], check=True)
    return library


def install_scripts(prefix, tcl, tk):
    for vendor, name in ((tcl, "tcl8.5"), (tk, "tk8.5")):
        scripts = prefix / "lib" / name
        shutil.copytree(vendor / "library", scripts)
        shutil.copy2(vendor / "license.terms", scripts)
    init = prefix / "lib/tk8.5/tk.tcl"
    text = init.read_text(encoding="utf-8")
    marker = "if {![llength [info commands tk_chooseColor]]} {"
    if text.count(marker) != 1:
        raise SystemExit(f"Unsupported common-dialog definitions in {init}")
    # Let Tk's existing script implementations supply Win9x's wide dialogs.
    init.write_text(text.replace(marker, """\
if {$::tcl_platform(platform) eq "windows" && $::tcl_platform(os) eq "Windows 95"} {
    foreach dialog {tk_chooseColor tk_getOpenFile tk_getSaveFile tk_messageBox tk_chooseDirectory} {
        if {[llength [info commands ::$dialog]]} {
            rename ::$dialog {}
        }
    }
}
\n""" + marker), encoding="utf-8")

    theme = prefix / "lib/tk8.5/ttk/winTheme.tcl"
    text = theme.read_text(encoding="utf-8")
    embossed = "-embossed [list disabled 1]"
    if text.count(embossed) != 1:
        raise SystemExit(f"Unexpected embossed setting in {theme}")
    # An interned Tcl literal can acquire an integer representation elsewhere.
    # Give the theme a string value so querying and copying its map agree.
    theme.write_text(text.replace(embossed, "-embossed [list disabled [format %s 1]]"),
                     encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tcl", type=Path, required=True, help="Tcl 8.5.19 source tree")
    parser.add_argument("--tk", type=Path, required=True, help="Tk 8.5.19 source tree")
    parser.add_argument("--sysroot", type=Path, required=True,
                        help="i686 MinGW-w64 MSVCRT toolchain with gcc and windres")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    tcl, tk = args.tcl.resolve(), args.tk.resolve()
    toolchain = args.sysroot.resolve()
    gcc = toolchain / "bin/gcc.exe"
    windres = toolchain / "bin/windres.exe"
    for program in (gcc, windres):
        if not program.is_file():
            parser.error(f"tool not found: {program}")
    if not (toolchain / "i686-w64-mingw32").is_dir():
        parser.error(f"expected an i686 MinGW-w64 sysroot: {toolchain}")
    for tree, name in ((tcl, "tcl"), (tk, "tk")):
        header = tree / "generic" / (name + ".h")
        if not header.is_file() or not re.search(
            rf'^#define\s+{name.upper()}_PATCH_LEVEL\s+"8\.5\.19"',
            header.read_text(encoding="utf-8"), re.M,
        ):
            parser.error(f"expected {name} 8.5.19 source tree: {tree}")

    OUTPUT.mkdir(parents=True, exist_ok=True)
    work = Path(mkdtemp(prefix="tcltk-", dir=OUTPUT))
    prefix = work / "prefix"
    for folder in ("bin", "include", "lib"):
        (prefix / folder).mkdir(parents=True, exist_ok=True)
    print(f"Building Tcl/Tk. Logs under {work}", flush=True)
    target = [
        gcc, "-std=gnu99", "-O2", "-march=i686", "-mno-sse", "-mno-sse2",
        "-D_WIN32_WINNT=0x0500", "-D_USE_32BIT_TIME_T=", "-DTCL_THREADS=1",
        "-DHAVE_NO_SEH=1", "-Wno-incompatible-pointer-types",
        "-Wno-implicit-function-declaration", "-Wno-int-conversion",
    ]
    compat_sources = [HERE / "tcltk_compat.c", HERE / "win9x_no_image_tls.c"]
    tcl_dirs = [tcl / name for name in ("win", "generic", "libtommath")]
    tcl_sources = project_sources(tcl, ("GENERIC_OBJS", "TOMMATH_OBJS", "WIN_OBJS"), tcl_dirs)
    tcl_library = build_library(
        target, work, "tcl85", [*tcl_sources, *compat_sources], tcl_dirs,
        # TclFormatInt detects LONG_MIN by negating it and checking for wraparound.
        ["-fwrapv", "-DBUILD_tcl", "-DTCL_TOMMATH", "-DMP_PREC=4", "-DHAVE_LIMITS_H=1",
         "-DHAVE_STDLIB_H=1", "-DHAVE_STRING_H=1", '-DTCL_PIPE_DLL="tclpip85.dll"'],
        ["-luser32", "-lws2_32", "-ladvapi32", "-lshell32"], args.jobs,
    )
    tk_dirs = [tk / name for name in ("win", "generic", "unix", "xlib", "bitmaps", "generic/ttk")]
    tk_sources = project_sources(tk, ("TK_OBJS", "XLIB_OBJS", "TTK_OBJS"), tk_dirs)
    resources = work / "tk_base.o"
    subprocess.run([
        windres, "-J", "rc", "-O", "coff", "-i", "tk_base.rc", "-o", resources,
    ], cwd=tk / "win/rc", check=True)
    build_library(
        target, work, "tk85", [*tk_sources, tcl / "generic/tclStubLib.c", *compat_sources],
        [*tk_dirs, *tcl_dirs],
        ["-DBUILD_tk", "-DUSE_TCL_STUBS", "-DOEMRESOURCE", "-include", HERE / "tcltk_compat.h"],
        [tcl_library, "-lgdi32", "-luser32", "-limm32", "-lcomdlg32", "-lcomctl32",
         "-lshell32", "-lole32", "-loleaut32", "-luuid", "-ladvapi32"],
        args.jobs, resources=[resources],
    )
    for vendor, names in (
        (tcl, ("tcl.h", "tclDecls.h", "tclPlatDecls.h", "tclTomMath.h", "tclTomMathDecls.h")),
        (tk, ("tk.h", "tkDecls.h", "tkPlatDecls.h", "tkIntXlibDecls.h")),
    ):
        for name in names:
            shutil.copy2(vendor / "generic" / name, prefix / "include")
    shutil.copytree(tk / "xlib/X11", prefix / "include/X11")
    install_scripts(prefix, tcl, tk)
    print(f'Pass --tcltk "{prefix}" to build.py')


if __name__ == "__main__":
    main()
