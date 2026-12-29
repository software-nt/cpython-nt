"""Build static OpenSSL 1.0.2t for the MinGW/MSVCRT Python 2 package."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
from tempfile import mkdtemp

from build import PCBUILD


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True, help="unmodified OpenSSL 1.0.2t source tree")
    parser.add_argument("--sysroot", type=Path, required=True, help="i686 MinGW-w64 MSVCRT toolchain")
    parser.add_argument("--tools-bin", type=Path, required=True,
                        help="directory containing Perl and sh, such as Git for Windows usr/bin")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")
    source, toolchain, tools = args.source.resolve(), args.sysroot.resolve(), args.tools_bin.resolve()
    perl, make = tools / "perl.exe", toolchain / "bin/mingw32-make.exe"
    for file in (perl, make, tools / "sh.exe", toolchain / "bin/gcc.exe", source / "Configure"):
        if not file.is_file():
            parser.error("file not found: " + str(file))
    if "OpenSSL 1.0.2t " not in (source / "crypto/opensslv.h").read_text():
        parser.error("expected OpenSSL 1.0.2t sources")
    directory = PCBUILD / "obj/legacy-openssl"
    directory.mkdir(parents=True, exist_ok=True)
    work = Path(mkdtemp(prefix="universal-", dir=directory))
    clone, prefix = work / "source", work / "prefix"
    shutil.copytree(source, clone, ignore=shutil.ignore_patterns(".git"))

    # Win95 rejects CP_UTF8 with ERROR_INVALID_PARAMETER, even for ASCII.
    # Preserve OpenSSL's ANSI fallback when its UTF-8 conversion is unavailable.
    bio = clone / "crypto/bio/bss_file.c"
    text = bio.read_text()
    marker = "} else if (GetLastError() == ERROR_NO_UNICODE_TRANSLATION) {"
    if text.count(marker) != 1:
        raise ValueError("unexpected OpenSSL file BIO implementation")
    bio.write_text(text.replace(marker,
        "} else if (GetLastError() == ERROR_NO_UNICODE_TRANSLATION ||\n"
        "               GetLastError() == ERROR_INVALID_PARAMETER) {"))
    env = os.environ.copy()
    env["PATH"] = os.pathsep.join((str(toolchain / "bin"), str(tools), env["PATH"]))
    env["LC_ALL"] = "C"
    env["LC_CTYPE"] = "C"
    # Native Windows make otherwise inherits the user's interactive shell.
    env["SHELL"] = str(tools / "sh.exe")
    env["MAKESHELL"] = str(tools / "sh.exe")
    env.pop("MAKEFLAGS", None)
    env.pop("MFLAGS", None)
    log = work / "build.log"
    print("Building OpenSSL. Log at " + str(log), flush=True)
    with log.open("wb") as output:
        subprocess.run([
            perl, "Configure", "mingw", "no-asm", "no-shared", "no-dso", "no-engine",
            "-std=gnu99", "-march=i686", "-mno-sse", "-mno-sse2",
            "-D_WIN32_WINNT=0x0400", "-DWINVER=0x0400", "-D_USE_32BIT_TIME_T",
            "-DWIN32_LEAN_AND_MEAN", "-D__USE_MINGW_ANSI_STDIO=0",
            "-Wno-incompatible-pointer-types", "-Wno-implicit-function-declaration",
            "-Wno-implicit-int", "--prefix=" + prefix.as_posix(),
        ], cwd=clone, env=env, stdout=output, stderr=subprocess.STDOUT, check=True, timeout=120)
        options = ["SHELL=" + (tools / "sh.exe").as_posix(), "PERL=perl"]
        # CPython's external source snapshot includes an MSVC buildinf.h.
        # Generate the matching MinGW header before scanning dependencies.
        subprocess.run([make, "-C", "crypto", *options, "-B", "buildinf.h"],
                       cwd=clone, env=env, stdout=output, stderr=subprocess.STDOUT,
                       check=True, timeout=120)
        # The source archive's dependency lists include optional engine headers.
        subprocess.run([make, *options, "depend"], cwd=clone, env=env,
                       stdout=output, stderr=subprocess.STDOUT, check=True, timeout=600)
        subprocess.run([make, "-j", str(args.jobs), *options, "build_libs"],
                       cwd=clone, env=env, stdout=output, stderr=subprocess.STDOUT, check=True,
                       timeout=1800)
    shutil.copytree(clone / "include/openssl", prefix / "include/openssl")
    for name in ("libssl.a", "libcrypto.a"):
        shutil.copy2(clone / name, prefix / name)
    shutil.copy2(clone / "LICENSE", prefix)
    print('Pass --openssl "' + str(prefix) + '" to build.py')


if __name__ == "__main__":
    main()
