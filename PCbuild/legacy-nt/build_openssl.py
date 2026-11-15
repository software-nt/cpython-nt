"""Build the optional legacy Windows OpenSSL dependency from source."""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
from tempfile import mkdtemp

from build import HERE, OUTPUT


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source", type=Path, required=True,
                        help="unmodified OpenSSL 3.5.9 source tree")
    parser.add_argument("--sysroot", type=Path, required=True,
                        help="i686 MinGW-w64 MSVCRT toolchain")
    parser.add_argument("--msys-bin", type=Path, required=True,
                        help="MSYS2 directory containing bash.exe")
    parser.add_argument("--tools-bin", type=Path,
                        help="directory containing MSYS2 perl.exe and make.exe (defaults to --msys-bin)")
    parser.add_argument("--patch", type=Path, required=True,
                        help="GNU patch.exe, for example from Git for Windows")
    parser.add_argument("--jobs", type=int, default=4)
    args = parser.parse_args()
    if args.jobs < 1:
        parser.error("--jobs must be positive")

    source = args.source.resolve()
    msys = args.msys_bin.resolve()
    tools = (args.tools_bin or msys).resolve()
    patch = args.patch.resolve()
    toolchain = args.sysroot.resolve()
    for required in (
        source / "Configure", patch, msys / "bash.exe",
        tools / "make.exe", tools / "perl.exe", toolchain / "bin/gcc.exe",
    ):
        if not required.is_file():
            parser.error(f"file not found: {required}")
    if not (toolchain / "i686-w64-mingw32").is_dir():
        parser.error(f"expected an i686 MinGW-w64 sysroot: {toolchain}")

    OUTPUT.mkdir(parents=True, exist_ok=True)
    work = Path(mkdtemp(prefix="openssl-", dir=OUTPUT))
    clone = work / "source"
    build = work / "build"
    build.mkdir()
    shutil.copytree(source, clone, ignore=shutil.ignore_patterns(".git"))
    subprocess.run([
        patch, "--batch", "--forward", "--fuzz=0", "-p1",
        "-i", HERE / "openssl-3.5.9.patch",
    ], cwd=clone, check=True)

    env = os.environ.copy()
    env["PATH"] = os.pathsep.join(
        (str(tools), str(toolchain / "bin"), str(msys), env["PATH"])
    )
    env["LC_ALL"] = "C"
    env["LC_CTYPE"] = "C"
    script = r"""
set -e
tools="$(cygpath -u "$1")"
export PERL5LIB="$tools/../lib/perl5/core_perl:$tools/../share/perl5/core_perl${PERL5LIB:+:$PERL5LIB}"
perl="$tools/perl.exe"
make="$tools/make.exe"
"$perl" ../source/Configure mingw shared no-asm no-tests no-apps \
    -D_WIN32_WINNT=0x0400 -DWINVER=0x0400 -D__USE_MINGW_ANSI_STDIO=0 \
    -march=i686 -mno-sse -mno-sse2 \
    -Wl,--major-os-version,4,--minor-os-version,0,--major-subsystem-version,4,--minor-subsystem-version,0
"$make" -j "$2" "PERL=$perl" build_generated
gcc -c "$3" -o no-image-tls.o
exec "$make" -j "$2" "PERL=$perl" 'EX_LIBS=no-image-tls.o' build_libs_nodep
"""
    log = build / "build.log"
    print(f"Building OpenSSL. Log at {log}", flush=True)
    with log.open("wb") as output:
        subprocess.run([
            msys / "bash.exe", "--noprofile", "--norc", "-c", script, "_",
            tools.as_posix(), str(args.jobs), (HERE / "win9x_no_image_tls.c").as_posix(),
        ], cwd=build, env=env, stdout=output, stderr=subprocess.STDOUT, check=True)

    prefix = work / "prefix"
    include = prefix / "include/openssl"
    shutil.copytree(clone / "include/openssl", include)
    shutil.copytree(build / "include/openssl", include, dirs_exist_ok=True)
    for folder, names in (
        ("bin", ("libcrypto-3.dll", "libssl-3.dll")),
        ("lib", ("libcrypto.dll.a", "libssl.dll.a")),
    ):
        (prefix / folder).mkdir()
        for name in names:
            shutil.copy2(build / name, prefix / folder / name)
    print(f"Pass --openssl \"{prefix}\" to build.py")


if __name__ == "__main__":
    main()
