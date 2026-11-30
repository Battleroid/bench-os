"""Checks a native app's imports against the Bench OS app SDK (firmware/main/sdk_exports.txt and
the libraries tools/gen_sdk_syms.py exports), so a missing name fails the build, not the launch.

    python bench_app_check.py --nm NM --exports bench_sdk_exports.txt APP.elf"""
import argparse, subprocess, sys

ap = argparse.ArgumentParser()
ap.add_argument("--nm", required=True)
ap.add_argument("--exports", required=True)
ap.add_argument("elf")
a = ap.parse_args()
have = set(l.strip() for l in open(a.exports, encoding="utf-8") if l.strip())
out = subprocess.run([a.nm, "-D", "--undefined-only", a.elf], capture_output=True, text=True).stdout
need = sorted(set(l.split()[-1] for l in out.splitlines() if l.strip()))
missing = [n for n in need if n not in have]
if missing:
    print(f"{a.elf}: Bench OS's SDK doesn't export {len(missing)} name(s) this app uses:", file=sys.stderr)
    for n in missing:
        print(f"    {n}", file=sys.stderr)
    print("Add them to firmware/main/sdk_exports.txt (and rebuild the firmware), or stop using them.", file=sys.stderr)
    sys.exit(1)
print(f"{a.elf}: {len(need)} imports, all in the SDK")
