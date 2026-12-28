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


def patch_text_undo(source):
    text = source.read_text(encoding="utf-8")
    replacements = (
        (
            '\t"modified", "redo", "reset", "separator", "undo", NULL',
            '\t"canundo", "canredo", "modified", "redo", "reset", "separator", "undo", NULL',
        ),
        (
            "\tEDIT_MODIFIED, EDIT_REDO, EDIT_RESET, EDIT_SEPARATOR, EDIT_UNDO",
            "\tEDIT_CANUNDO, EDIT_CANREDO, EDIT_MODIFIED, EDIT_REDO, EDIT_RESET,\n"
            "\tEDIT_SEPARATOR, EDIT_UNDO",
        ),
        (
            "    case EDIT_MODIFIED:\n",
            """\
    case EDIT_CANUNDO:
    case EDIT_CANREDO: {
\tTkUndoRedoStack *stack = textPtr->sharedTextPtr->undoStack;
\tTkUndoAtom *top = index == EDIT_CANUNDO ? stack->undoStack : stack->redoStack;

\tif (objc != 3) {
\t    Tcl_WrongNumArgs(interp, 3, objv, NULL);
\t    return TCL_ERROR;
\t}
\tTcl_SetObjResult(interp, Tcl_NewBooleanObj(
\t\ttextPtr->sharedTextPtr->undo && top != NULL));
\tbreak;
    }
    case EDIT_MODIFIED:
""",
        ),
    )
    for before, after in replacements:
        if text.count(before) != 1:
            raise SystemExit(f"Unexpected undo command implementation in {source}")
        text = text.replace(before, after)
    source.write_text(text, encoding="utf-8")
    return source


def patch_text_sync(source):
    text = source.read_text(encoding="utf-8")
    replacements = (
        (
            "static int\nTextWidgetObjCmd(",
            "extern int TkTextSyncCmd(TkText *, Tcl_Interp *, int,\n"
            "\tTcl_Obj *const [], int);\n\n"
            "static int\nTextWidgetObjCmd(",
        ),
        (
            '"mark", "peer", "replace", "scan", "search", "see", "tag", "window",',
            '"mark", "peer", "pendingsync", "replace", "scan", "search", "see",\n'
            '\t"sync", "tag", "window",',
        ),
        (
            "TEXT_PEER, TEXT_REPLACE, TEXT_SCAN, TEXT_SEARCH, TEXT_SEE,\n\tTEXT_TAG",
            "TEXT_PEER, TEXT_PENDINGSYNC, TEXT_REPLACE, TEXT_SCAN, TEXT_SEARCH,\n"
            "\tTEXT_SEE, TEXT_SYNC, TEXT_TAG",
        ),
        (
            "    case TEXT_TAG:\n",
            "    case TEXT_PENDINGSYNC:\n"
            "    case TEXT_SYNC:\n"
            "\tresult = TkTextSyncCmd(textPtr, interp, objc, objv,\n"
            "\t\tindex == TEXT_PENDINGSYNC);\n"
            "\tbreak;\n"
            "    case TEXT_TAG:\n",
        ),
    )
    for before, after in replacements:
        if text.count(before) != 1:
            raise SystemExit(f"Unexpected text command implementation in {source}")
        text = text.replace(before, after)
    source.write_text(text, encoding="utf-8")
    return source


def patch_text_metrics(source, work):
    text = source.read_text(encoding="utf-8")
    replacements = (
        (
            "    Tcl_TimerToken lineUpdateTimer;",
            "    int metricsPending;\n"
            "    Tcl_Obj *syncCommand;\n"
            "    Tcl_TimerToken lineUpdateTimer;",
        ),
        (
            "static void\t\tAsyncUpdateLineMetrics(ClientData clientData);",
            '#include "tk85_text_sync.h"\n\n'
            "static void\t\tAsyncUpdateLineMetrics(ClientData clientData);",
        ),
        (
            "    dInfoPtr->lineUpdateTimer = NULL;\n    dInfoPtr->scrollbarTimer = NULL;",
            "    dInfoPtr->metricsPending = 0;\n"
            "    dInfoPtr->syncCommand = NULL;\n"
            "    dInfoPtr->lineUpdateTimer = NULL;\n    dInfoPtr->scrollbarTimer = NULL;",
        ),
        (
            "    if (dInfoPtr->lineUpdateTimer != NULL) {\n"
            "\tTcl_DeleteTimerHandler(dInfoPtr->lineUpdateTimer);",
            "    CancelTextSyncCallback(textPtr);\n"
            "    if (dInfoPtr->lineUpdateTimer != NULL) {\n"
            "\tTcl_DeleteTimerHandler(dInfoPtr->lineUpdateTimer);",
        ),
        (
            "\t * The widget has been deleted, or is not mapped. Don't do anything.\n"
            "\t */\n\n"
            "\tif (--textPtr->refCount == 0) {",
            "\t * A sync callback can also finish layout for an unmapped widget.\n"
            "\t */\n"
            "\tif (textPtr->tkwin != NULL && !(textPtr->flags & DESTROYED)) {\n"
            "\t    QueueTextSyncCallback(textPtr);\n"
            "\t}\n"
            "\tif (--textPtr->refCount == 0) {",
        ),
        (
            "\ttextPtr->refCount--;\n\tif (textPtr->refCount == 0) {\n"
            "\t    ckfree((char *) textPtr);\n\t}\n\treturn;\n"
            "    }\n    dInfoPtr->currentMetricUpdateLine = lineNum;",
            "\tdInfoPtr->metricsPending = 0;\n"
            "\tQueueTextSyncCallback(textPtr);\n"
            "\ttextPtr->refCount--;\n\tif (textPtr->refCount == 0) {\n"
            "\t    ckfree((char *) textPtr);\n\t}\n\treturn;\n"
            "    }\n    dInfoPtr->currentMetricUpdateLine = lineNum;",
        ),
        (
            "     * Now re-set the current update calculations.\n     */\n\n",
            "     * Now re-set the current update calculations.\n     */\n\n"
            "    dInfoPtr->metricsPending = 1;\n",
        ),
        (
            "    if (mask & TK_TEXT_LINE_GEOMETRY) {\n",
            "    if (mask & TK_TEXT_LINE_GEOMETRY) {\n"
            "\tdInfoPtr->metricsPending = 1;\n",
        ),
    )
    for before, after in replacements:
        if text.count(before) != 1:
            raise SystemExit(f"Unexpected metric update implementation in {source}")
        text = text.replace(before, after)
    patched = work / source.name
    patched.write_text(text, encoding="utf-8")
    return patched


def patch_fontchooser(source, work):
    text = source.read_text(encoding="utf-8")
    if source.name == "tkWinDialog.c":
        text += '\n#include "tk85_fontchooser.h"\n'
    else:
        replacements = (
            (
                "int\nTk_TkObjCmd(",
                "extern int TkFontChooserObjCmd(Tk_Window, Tcl_Interp *, int,\n"
                "\tTcl_Obj *const []);\n\n"
                "int\nTk_TkObjCmd(",
            ),
            ('"inactive",\tNULL', '"inactive",\t"fontchooser",\tNULL'),
            ("TK_WINDOWINGSYSTEM,\t\tTK_INACTIVE", "TK_WINDOWINGSYSTEM,\t\tTK_INACTIVE,\tTK_FONTCHOOSER"),
            (
                "    case TK_APPNAME: {\n",
                "    case TK_FONTCHOOSER:\n"
                "\treturn TkFontChooserObjCmd(tkwin, interp, objc, objv);\n"
                "    case TK_APPNAME: {\n",
            ),
        )
        for before, after in replacements:
            if text.count(before) != 1:
                raise SystemExit(f"Unexpected Tk command implementation in {source}")
            text = text.replace(before, after)
    patched = work / source.name
    patched.write_text(text, encoding="utf-8")
    return patched


def patch_canvas_rotation(source, work):
    # The patch is against the supported Tk 8.5.19 sources. Match the original
    # lines exactly and leave the dependency tree untouched.
    patch = (HERE / "tk85_canvas_rotation.patch").read_text(encoding="utf-8")
    overlay = work / "canvas-rotation"
    for section in patch.split("\n--- a/")[1:]:
        name, destination, hunks = section.split("\n", 2)
        if destination != "+++ b/" + name:
            raise SystemExit(f"Unexpected canvas rotation patch destination: {destination}")
        original = (source / name).read_text(encoding="utf-8").split("\n")
        result = []
        cursor = 0
        for hunk in re.split(r"\n(?=@@ )", hunks.rstrip("\n")):
            header, *lines = hunk.split("\n")
            start = int(re.match(r"@@ -(\d+)", header)[1]) - 1
            before = [line[1:] for line in lines if line.startswith((" ", "-"))]
            if start < cursor or original[start:start + len(before)] != before:
                raise SystemExit(f"Unexpected canvas rotation patch context in {name} {header}")
            result.extend(original[cursor:start])
            result.extend(line[1:] for line in lines if line.startswith((" ", "+")))
            cursor = start + len(before)
        result.extend(original[cursor:])
        patched = overlay / name
        patched.parent.mkdir(parents=True, exist_ok=True)
        patched.write_text("\n".join(result), encoding="utf-8")
    return overlay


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
    canvas_rotation = patch_canvas_rotation(tk, work)
    tk_sources = []
    for source in project_sources(tk, ("TK_OBJS", "XLIB_OBJS", "TTK_OBJS"), tk_dirs):
        rotated = canvas_rotation / source.relative_to(tk)
        if rotated.is_file():
            source = rotated
        elif source.name == "tkText.c":
            source = patch_text_sync(patch_text_undo(patch_text_search(source, work)))
        elif source.name == "tkTextDisp.c":
            source = patch_text_metrics(source, work)
        elif source.name in ("tkCmds.c", "tkWinDialog.c"):
            source = patch_fontchooser(source, work)
        tk_sources.append(source)
    resources = work / "tk_base.o"
    subprocess.run([
        windres, "-J", "rc", "-O", "coff", "-i", "tk_base.rc", "-o", resources,
    ], cwd=tk / "win/rc", check=True)
    build_library(
        target, work, "tk85", [*tk_sources, tcl / "generic/tclStubLib.c", *compat_sources],
        [canvas_rotation / "generic", *tk_dirs, *tcl_dirs, HERE],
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
    shutil.copy2(canvas_rotation / "library/mkpsenc.tcl", prefix / "lib/tk8.5/mkpsenc.tcl")
    print(f'Pass --tcltk "{prefix}" to build.py')


if __name__ == "__main__":
    main()
