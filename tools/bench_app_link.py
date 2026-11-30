"""Links a native Bench OS app (t5desk/project_include.cmake): the component's archive, whole, into a
position-independent shared object whose entry is bench_app_main. It takes the CPU flags from the
build's toolchain/cflags but not picolibc's specs, which would bring a linker script and libc that
aren't for code loaded at run time.

    python bench_app_link.py --cc GCC --cflags build/toolchain/cflags --out APP.elf LIB.a"""
import argparse, shlex, subprocess, sys

ap = argparse.ArgumentParser()
ap.add_argument("--cc", required=True)
ap.add_argument("--cflags", required=True)
ap.add_argument("--out", required=True)
ap.add_argument("lib")
a = ap.parse_args()
flags = [f for f in shlex.split(open(a.cflags, encoding="utf-8").read().replace("\\", "/")) if f.startswith(("-march", "-mabi"))]
cmd = [a.cc, *flags, "-shared", "-fPIC", "-nostdlib", "-nostartfiles", "-e", "bench_app_main", "-Wl,--gc-sections",
       "-Wl,-z,max-page-size=0x10", "-Wl,--whole-archive", a.lib, "-Wl,--no-whole-archive", "-o", a.out]
sys.exit(subprocess.run(cmd).returncode)
