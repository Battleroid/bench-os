"""Bake the desktop's fonts into LVGL C fonts.

    tools/.venv/Scripts/python.exe tools/bake_fonts.py            # open set (committed)
    tools/.venv/Scripts/python.exe tools/bake_fonts.py --local    # your local fonts (never committed)

Open set: Archivo (variable, OFL) cut to static instances at 82 % width, and Obel Mono (variable
WOFF2, OFL) cut to static weights. Output: firmware/components/t5fonts/open/.

Local set: put TTF/OTF files in design/fonts/local/ (git-ignored). A file whose name contains
"chicago" replaces the sans roles (titles, menus, text) and one containing "geneva" the label and
number roles. Output: firmware/components/t5fonts/local/ (git-ignored), which the build prefers
when it exists. Delete that folder to go back to the open set.

lv_font_conv (npx, pinned) renders every role at each UI scale, 4 bpp.
"""
import pathlib
import subprocess
import sys
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "design" / "fonts"
LOCAL = SRC / "local"
FONTS_DIR = ROOT / "firmware" / "components" / "t5fonts"
WORK = SRC / "build"
LV_FONT_CONV = "lv_font_conv@1.5.2"

# Latin-1, plus bullets and arrows used by the UI.
RANGES = "0x20-0x7E,0xA0-0xFF,0x2022,0x2026,0x2190-0x2193,0x2318,0x25A0,0x25B2,0x25BC,0x25CF,0x2713"

# Roles at 1x (points): (role, sans or mono family, weight for the open set, size)
ROLES = [
    ("title", "sans", 700, 15),   # window titles
    ("ui",    "sans", 600, 14),   # menubar, menus, buttons
    ("body",  "sans", 500, 12),   # body text, alerts, text fields
    ("label", "mono", 400, 10),   # eyebrows, axis labels
    ("meta",  "mono", 400, 12),   # list cells, info strips, control strip
    ("value", "mono", 500, 20),   # stat values
    ("hero",  "mono", 500, 30),   # hero values
]
SCALES = [("s1", 1.0), ("s15", 1.5), ("s2", 2.0)]


def open_source(family, weight):
    WORK.mkdir(parents=True, exist_ok=True)
    if family == "sans":
        p = WORK / f"archivo-{weight}.ttf"
        if not p.exists():
            instancer.instantiateVariableFont(TTFont(SRC / "src" / "Archivo-VF.ttf"), {"wdth": 82, "wght": weight}).save(p)
    else:
        p = WORK / f"obel-{weight}.ttf"
        if not p.exists():
            vf = TTFont(SRC / "ObelMono-VF.woff2")
            vf.flavor = None
            instancer.instantiateVariableFont(vf, {"wght": weight}).save(p)
    return p


# Local pixel fonts (from tools/macbitmap_to_ttf.py, named Family-<px>.ttf): the strike each role
# uses. Sizes become strike px x UI scale, so pixels stay whole (2 x 2 at the default 2x).
LOCAL_ROLES = {"title": "chicago-15", "ui": "chicago-15", "body": "geneva-12", "label": "geneva-12",
               "meta": "geneva-12", "value": "geneva-18", "hero": "geneva-28"}


def local_sources():
    files = {f.stem.lower(): f for f in LOCAL.glob("*") if f.suffix.lower() in (".ttf", ".otf")} if LOCAL.exists() else {}
    if not files:
        sys.exit(f"no fonts in {LOCAL}: convert some with tools/macbitmap_to_ttf.py")
    out = {}
    for role, want in LOCAL_ROLES.items():
        f = files.get(want) or next((v for k, v in files.items() if k.startswith(want.split("-")[0])), None)
        if f:
            px = int(f.stem.split("-")[-1]) if f.stem.split("-")[-1].isdigit() else None
            out[role] = (f, px)
    return out


def ranges_for(path):
    """Only the requested code points this font has (lv_font_conv rejects empty ranges)."""
    have = set(TTFont(path).getBestCmap())
    want = []
    for part in RANGES.split(","):
        a, _, b = part.partition("-")
        want += range(int(a, 16), int(b or a, 16) + 1)
    missing = [hex(c) for c in want if c not in have and c > 0x7E]
    if missing:
        print("  missing in", path.name, ":", " ".join(missing))
    return ",".join(hex(c) for c in sorted(c for c in want if c in have))


def main():
    local = "--local" in sys.argv
    out = FONTS_DIR / ("local" if local else "open")
    if local:
        lfonts = local_sources()
        print("local fonts:", {r: f.name for r, (f, _) in lfonts.items()})
    out.mkdir(parents=True, exist_ok=True)
    for old in out.glob("t5f_*.c"):
        old.unlink()
    names = []
    for sn, sc in SCALES:
        for role, fam, weight, pt in ROLES:
            src, size = None, round(pt * sc)
            if local and role in lfonts:
                src, px = lfonts[role]
                if px:
                    size = round(px * sc)
            src = src or open_source(fam, weight)
            name = f"{role}_{sn}"
            names.append(name)
            cmd = ["npx", "--yes", LV_FONT_CONV, "--bpp", "4", "--size", str(size), "--no-compress",
                   "--font", str(src), "--range", ranges_for(src), "--format", "lvgl",
                   "--lv-include", "lvgl.h", "-o", str(out / f"t5f_{name}.c")]   # the file name names the font
            print(name, src.name, size)
            subprocess.run(cmd, check=True, shell=sys.platform == "win32")
    who = "your local fonts (not for redistribution)" if local else "Archivo and Obel Mono, both SIL OFL 1.1"
    hdr = ["#pragma once", f"/* Generated by tools/bake_fonts.py: {who}. */", '#include "lvgl.h"']
    hdr += [f"LV_FONT_DECLARE(t5f_{n});" for n in names]
    hdr += ["", "/* t5f_sets[scale index][role]: scale index 0 = 1x, 1 = 1.5x, 2 = 2x */",
            "enum { T5F_" + ", T5F_".join(r[0].upper() for r in ROLES) + ", T5F_ROLES };",
            "#define T5F_SCALES " + str(len(SCALES)),
            "static const lv_font_t *const t5f_sets[T5F_SCALES][T5F_ROLES] = {"]
    for sn, _ in SCALES:
        hdr.append("    { " + ", ".join(f"&t5f_{r[0]}_{sn}" for r in ROLES) + " },")
    hdr.append("};")
    (out / "include").mkdir(exist_ok=True)
    (out / "include" / "t5fonts.h").write_text("\n".join(hdr) + "\n")
    print("wrote", out)


if __name__ == "__main__":
    main()
