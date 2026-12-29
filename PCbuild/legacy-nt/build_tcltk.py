"""Build Tcl/Tk 8.5.19 for the consolidated Python 2 Windows package."""

import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import mkdtemp

from build import HERE, PCBUILD, check_image_tls

OUTPUT = PCBUILD / "obj/legacy-tcltk"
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


def patch_ansi_path_validation(source, work):
    # In the ANSI path validator, high bytes are not control characters.
    # A double-byte character can also contain a reserved ASCII trail byte.
    text = source.read_text(encoding="utf-8")
    before = "\twhile (len-->0) {\n\t    if ((*p < ' ')"
    after = (
        "\twhile (len-->0) {\n"
        "\t    if (len > 0 && IsDBCSLeadByte((BYTE)*p)) {\n"
        "\t\tp += 2;\n"
        "\t\t--len;\n"
        "\t\tcontinue;\n"
        "\t    }\n"
        "\t    if (((unsigned char)*p < ' ')"
    )
    if text.count(before) != 1:
        raise SystemExit(f"Unexpected ANSI path validation in {source}")
    patched = work / source.name
    patched.write_text(text.replace(before, after), encoding="utf-8")
    return patched


def patch_text_search(source, work):
    # Advance past empty exact matches by one Tcl character. A backwards
    # search must also stop at the line boundary before reusing its offset.
    text = source.read_text(encoding="utf-8")
    replacements = (
        (
            "\t\t\t} else {\n\t\t\t    p = startOfLine + lastOffset -1;\n",
            "\t\t\t} else if (matchLength == 0) {\n"
            "\t\t\t    if (lastOffset <= firstOffset) {\n"
            "\t\t\t\tbreak;\n"
            "\t\t\t    }\n"
            "\t\t\t    p = Tcl_UtfPrev(startOfLine + lastOffset, startOfLine);\n"
            "\t\t\t} else {\n\t\t\t    p = startOfLine + lastOffset -1;\n",
        ),
        (
            "if (p[0] == c && !strncmp(p, pattern,\n"
            "\t\t\t\t    (unsigned)matchLength))",
            "if (matchLength == 0 || (p[0] == c && !strncmp(p, pattern,\n"
            "\t\t\t\t    (unsigned)matchLength)))",
        ),
        (
            "\t\tif (!searchSpecPtr->overlap) {\n"
            "\t\t    if (searchSpecPtr->backwards) {\n"
            "\t\t\talreadySearchOffset = p - startOfLine;\n",
            "\t\tif (matchLength == 0) {\n"
            "\t\t    if (searchSpecPtr->backwards) {\n"
            "\t\t\tif (matchOffset <= firstOffset) {\n"
            "\t\t\t    break;\n"
            "\t\t\t}\n"
            "\t\t\talreadySearchOffset = Tcl_UtfPrev(p, startOfLine) - startOfLine;\n"
            "\t\t    } else {\n"
            "\t\t\tfirstOffset = matchOffset + Tcl_UtfToUniChar(p, &ch);\n"
            "\t\t\tif (firstOffset >= lastOffset) {\n"
            "\t\t\t    break;\n"
            "\t\t\t}\n"
            "\t\t    }\n"
            "\t\t} else if (!searchSpecPtr->overlap) {\n"
            "\t\t    if (searchSpecPtr->backwards) {\n"
            "\t\t\talreadySearchOffset = p - startOfLine;\n",
        ),
        (
            "\t\t\t    alreadySearchOffset -= matchLength;\n",
            "\t\t\t    alreadySearchOffset -= matchLength;\n"
            "\t\t\t    if (alreadySearchOffset < firstOffset) {\n"
            "\t\t\t\talreadySearchOffset = -1;\n"
            "\t\t\t\tbreak;\n"
            "\t\t\t    }\n",
        ),
    )
    for before, after in replacements:
        if text.count(before) != 1:
            raise SystemExit(f"Unexpected exact-search implementation in {source}")
        text = text.replace(before, after)
    patched = work / source.name
    patched.write_text(text, encoding="utf-8")
    return patched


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
    check_image_tls(prefix / "bin" / (name + ".dll"))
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


def build_tix(target, work, source, tcl, tk, jobs):
    makefile = (source / "win/makefile.vc").read_text().replace("\\\n", " ")
    assignment = re.search(r'^TIX_DLL_OBJS\s*=([^\n]*)', makefile, re.M)[1]
    names = re.findall(r'\\(\w+)\.obj', assignment)
    directories = [source / "win", source / "generic", tk / "win", tk / "generic",
                   tk / "xlib", tcl / "win", tcl / "generic"]
    files = [next(folder / (name + ".c") for folder in directories
                  if (folder / (name + ".c")).is_file()) for name in names]
    files += [tcl / "generic/tclStubLib.c", tk / "generic/tkStubLib.c", HERE / "win9x_no_image_tls.c"]
    build_library(target, work, "tix84", files, directories,
                  ["-DBUILD_tix", "-DUSE_TCL_STUBS", "-DUSE_TK_STUBS", "-DTCL_THREADS=1",
                   "-Wno-implicit-int",
                   "-include", "windows.h"],
                  [work / "prefix/lib/libtcl85.dll.a", "-lgdi32", "-luser32", "-lcomctl32"],
                  jobs)
    scripts = work / "prefix/lib/Tix8.4.3"
    shutil.copytree(source / "library", scripts)
    shutil.copy2(source / "license.terms", scripts)
    shutil.copy2(work / "prefix/bin/tix84.dll", scripts)
    (scripts / "pkgIndex.tcl").write_text(
        'package ifneeded Tix 8.4.3 [list load [file join $dir tix84.dll] Tix]\n')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tcl", type=Path, required=True, help="Tcl 8.5.19 source tree")
    parser.add_argument("--tk", type=Path, required=True, help="Tk 8.5.19 source tree")
    parser.add_argument("--tix", type=Path, help="optional Tix 8.4.3 source tree")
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
    tcl_sources = [
        patch_ansi_path_validation(source, work) if source.name == "tclWinFile.c" else source
        for source in project_sources(tcl, ("GENERIC_OBJS", "TOMMATH_OBJS", "WIN_OBJS"), tcl_dirs)
    ]
    tcl_library = build_library(
        target, work, "tcl85", [*tcl_sources, *compat_sources], tcl_dirs,
        # TclFormatInt detects LONG_MIN by negating it and checking for wraparound.
        ["-fwrapv", "-DBUILD_tcl", "-DTCL_TOMMATH", "-DMP_PREC=4", "-DHAVE_LIMITS_H=1",
         "-DHAVE_STDLIB_H=1", "-DHAVE_STRING_H=1", '-DTCL_PIPE_DLL="tclpip85.dll"'],
        ["-luser32", "-lws2_32", "-ladvapi32", "-lshell32"], args.jobs,
    )
    tk_dirs = [tk / name for name in ("win", "generic", "unix", "xlib", "bitmaps", "generic/ttk")]
    tk_sources = [
        patch_text_search(source, work) if source.name == "tkText.c" else source
        for source in project_sources(tk, ("TK_OBJS", "XLIB_OBJS", "TTK_OBJS"), tk_dirs)
    ]
    resources = work / "tk_base.o"
    subprocess.run([
        windres, "-J", "rc", "-O", "coff", "-i", "tk_base.rc", "-o", resources,
    ], cwd=tk / "win/rc", check=True)
    build_library(
        target, work, "tk85", [*tk_sources, tcl / "generic/tclStubLib.c", *compat_sources],
        [*tk_dirs, *tcl_dirs, HERE],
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
    if args.tix:
        build_tix(target, work, args.tix.resolve(), tcl, tk, args.jobs)
    print(f'Pass --tcltk "{prefix}" to build.py')


if __name__ == "__main__":
    main()
