"""Convert classic Mac bitmap fonts (.dfont holding a bitmap-only sfnt: bhed/bloc/bdat) into
TrueType fonts whose outlines are exact pixel squares, for lv_font_conv.

    tools/.venv/Scripts/python.exe tools/macbitmap_to_ttf.py SRC.dfont [SRC2.dfont ...] OUTDIR

Each output is named <Family>-<px>.ttf (e.g. Chicago-15.ttf), with 100 font units per pixel, so
rendering it at a whole multiple of its pixel size (15, 30, 45 px) keeps every pixel crisp.
Meant for fonts you supply yourself; the outputs go to design/fonts/local/, which git ignores.
"""
import io
import pathlib
import struct
import sys
from fontTools.fontBuilder import FontBuilder
from fontTools.misc.macRes import ResourceReader
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.ttLib import TTFont, newTable

U = 100   # font units per pixel


def load_bitmap_sfnt(path):
    """Rebuild the bitmap sfnt from the resource fork as a TTFont with head/maxp/post/cmap/EBLC/EBDT."""
    rr = ResourceReader(str(path))
    raw = TTFont(io.BytesIO(rr.get("sfnt")[0].data), lazy=True).reader
    fam = None
    if "FOND" in rr.types:
        fam = rr.get("FOND")[0].name
    f = TTFont()
    h = newTable("head"); h.decompile(raw["bhed"], f); f["head"] = h
    m = newTable("maxp"); m.tableVersion = 0x00005000; m.numGlyphs = struct.unpack(">H", raw["maxp"][4:6])[0]; f["maxp"] = m
    p = newTable("post"); p.decompile(raw["post"], f); f["post"] = p
    c = newTable("cmap"); c.decompile(raw["cmap"], f); f["cmap"] = c
    l = newTable("EBLC"); l.decompile(raw["bloc"], f); f["EBLC"] = l
    b = newTable("EBDT"); b.decompile(raw["bdat"], f); f["EBDT"] = b
    return f, fam


def glyph_pixels(g):
    """Rows of booleans for an EBDT bitmap glyph (bit- or byte-aligned, 1 bpp)."""
    m = g.metrics
    rows = []
    for r in range(m.height):
        data = g.getRow(r, bitDepth=1, metrics=m)
        bits = []
        for byte in data:
            bits += [(byte >> (7 - k)) & 1 for k in range(8)]
        rows.append(bits[: m.width])
    return rows


def convert(src, outdir):
    f, fam = load_bitmap_sfnt(src)
    strike = f["EBLC"].strikes[0].bitmapSizeTable
    ppem = strike.ppemY
    asc, desc = strike.hori.ascender, -strike.hori.descender
    glyphs = f["EBDT"].strikeData[0]
    cmap = {cp: gn for cp, gn in f["cmap"].getBestCmap().items()}
    # Some strikes leave Mac Roman extras (periodcentered, degree, bullet...) out of the cmap:
    # map any named glyph that's missing by its Adobe Glyph List name.
    from fontTools import agl
    have = set(cmap.values())
    for gn in f.getGlyphOrder():
        if gn in have:
            continue
        u = agl.toUnicode(gn)
        if len(u) == 1 and ord(u) not in cmap:
            cmap[ord(u)] = gn
    family = (fam or pathlib.Path(src).stem.split("_")[0]).replace(" ", "")
    order = [".notdef"] + sorted({gn for gn in cmap.values() if gn != ".notdef"})
    outlines, metrics = {}, {}
    for gn in order:
        pen = TTGlyphPen(None)
        adv = ppem // 2
        g = glyphs.get(gn)
        try:
            if g is not None:
                g.metrics
        except Exception:
            g = None                      # a glyph record fontTools can't decode: leave it empty
        if g is not None:
            m = g.metrics
            adv = m.Advance
            for y, row in enumerate(glyph_pixels(g)):
                x = 0
                while x < len(row):           # one rectangle per horizontal run of pixels
                    if not row[x]:
                        x += 1
                        continue
                    x0 = x
                    while x < len(row) and row[x]:
                        x += 1
                    left, right = (m.BearingX + x0) * U, (m.BearingX + x) * U
                    top = (m.BearingY - y) * U
                    pen.moveTo((left, top - U)); pen.lineTo((left, top)); pen.lineTo((right, top)); pen.lineTo((right, top - U))
                    pen.closePath()
        outlines[gn] = pen.glyph()
        metrics[gn] = (adv * U, 0)
    # Symbols the UI uses that 1980s strikes don't have: drawn here as pixel glyphs sized to the
    # strike (middle dot, filled square, up/down triangles, filled circle).
    def add_pixels(cp, name, rows, adv):
        if cp in cmap:
            return
        pen = TTGlyphPen(None)
        top0 = (len(rows) + (asc - len(rows)) // 2)       # vertically centered on the x-height band
        for y, row in enumerate(rows):
            x = 0
            while x < len(row):
                if row[x] != "#":
                    x += 1
                    continue
                x0 = x
                while x < len(row) and row[x] == "#":
                    x += 1
                left, right, top = (1 + x0) * U, (1 + x) * U, (top0 - y) * U
                pen.moveTo((left, top - U)); pen.lineTo((left, top)); pen.lineTo((right, top)); pen.lineTo((right, top - U))
                pen.closePath()
        order.append(name)
        outlines[name] = pen.glyph()
        metrics[name] = (adv * U, 0)
        cmap[cp] = name

    s = max(3, (asc * 2) // 3)                    # symbol size in pixels
    d = max(1, s // 4)
    add_pixels(0x00B7, "uni00B7", ["#" * d] * d, d + 2)
    add_pixels(0x25A0, "uni25A0", ["#" * s] * s, s + 2)
    add_pixels(0x25B2, "uni25B2", [("." * ((s - w) // 2) + "#" * w) for w in [max(1, (i * s) // (s - 1) | 1) for i in range(s)]], s + 2)
    add_pixels(0x25BC, "uni25BC", [("." * ((s - w) // 2) + "#" * w) for w in [max(1, ((s - 1 - i) * s) // (s - 1) | 1) for i in range(s)]], s + 2)
    r = s / 2.0
    add_pixels(0x25CF, "uni25CF", ["".join("#" if (x + 0.5 - r) ** 2 + (y + 0.5 - r) ** 2 <= r * r else "." for x in range(s)) for y in range(s)], s + 2)

    fb = FontBuilder(ppem * U, isTTF=True)
    fb.setupGlyphOrder(order)
    fb.setupCharacterMap({cp: gn for cp, gn in cmap.items() if gn in outlines})
    fb.setupGlyf(outlines)
    fb.setupHorizontalMetrics(metrics)
    fb.setupHorizontalHeader(ascent=asc * U, descent=-desc * U)
    fb.setupOS2(sTypoAscender=asc * U, sTypoDescender=-desc * U, usWinAscent=asc * U, usWinDescent=desc * U)
    fb.setupNameTable({"familyName": family, "styleName": f"{ppem}px"})
    fb.setupPost()
    out = pathlib.Path(outdir) / f"{family}-{ppem}.ttf"
    fb.save(str(out))
    print(f"{src} -> {out.name}: {len(order)} glyphs, {ppem} px, ascent {asc}, descent {desc}")


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    pathlib.Path(sys.argv[-1]).mkdir(parents=True, exist_ok=True)
    for s in sys.argv[1:-1]:
        convert(s, sys.argv[-1])
