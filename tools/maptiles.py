"""Fetch an offline topographic map for Bench OS's Mesh app onto a microSD card.

    py -3 tools/maptiles.py --center 39.74,-104.99 --radius-km 25 --zoom 9-14 --out E:\\

Tiles come from the USGS National Map "USGSTopo" base map (public domain; USGS asks for the
credit line written to credit.txt). They're saved as <out>/maps/usgs-topo/<z>/<x>/<y>.png, the
layout the Mesh app reads. The script is deliberately polite: it lists how many tiles it would
fetch and stops unless you add --yes, refuses more than --max tiles, sends a plain User-Agent,
waits between requests, and skips tiles it already has, so it can be stopped and run again.

USGS covers the United States; elsewhere you'll get blank or missing tiles.
"""
import argparse, io, math, os, sys, time, urllib.request

SOURCE = "https://basemap.nationalmap.gov/arcgis/rest/services/USGSTopo/MapServer/tile/{z}/{y}/{x}"
CREDIT = "Map: U.S. Geological Survey, National Geospatial Program"
UA = "BenchOS-maptiles/0.1 (personal offline map, a few tiles)"


def tile_xy(lat, lon, z):
    n = 2 ** z
    x = int((lon + 180.0) / 360.0 * n)
    lr = math.radians(lat)
    y = int((1.0 - math.log(math.tan(lr) + 1.0 / math.cos(lr)) / math.pi) / 2.0 * n)
    return max(0, min(n - 1, x)), max(0, min(n - 1, y))


def tiles_for(lat, lon, radius_km, z):
    dlat = radius_km / 110.57
    dlon = radius_km / (111.32 * max(0.05, math.cos(math.radians(lat))))
    x1, y1 = tile_xy(lat + dlat, lon - dlon, z)
    x2, y2 = tile_xy(lat - dlat, lon + dlon, z)
    return [(z, x, y) for x in range(x1, x2 + 1) for y in range(y1, y2 + 1)]


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--center", required=True, help="lat,lon in degrees, e.g. 39.74,-104.99 (Denver)")
    ap.add_argument("--radius-km", type=float, default=20)
    ap.add_argument("--zoom", default="9-14", help="a zoom level or a range, e.g. 12 or 9-14 (USGS goes to 16 usefully)")
    ap.add_argument("--out", required=True, help="the microSD card (its root) or any folder")
    ap.add_argument("--max", type=int, default=4000, help="refuse to fetch more tiles than this")
    ap.add_argument("--delay", type=float, default=0.35, help="seconds between requests")
    ap.add_argument("--yes", action="store_true", help="fetch (without it, just say how many tiles)")
    a = ap.parse_args()
    lat, lon = (float(v) for v in a.center.split(","))
    z1, _, z2 = a.zoom.partition("-")
    zooms = range(int(z1), int(z2 or z1) + 1)
    if zooms.start < 1 or zooms.stop > 17:
        sys.exit("zoom levels 1 to 16 only")
    todo = [t for z in zooms for t in tiles_for(lat, lon, a.radius_km, z)]
    base = os.path.join(a.out, "maps", "usgs-topo")
    have = [t for t in todo if os.path.exists(os.path.join(base, str(t[0]), str(t[1]), f"{t[2]}.png"))]
    need = len(todo) - len(have)
    print(f"{len(todo)} tiles over zoom {zooms.start}-{zooms.stop - 1}, {len(have)} already there, {need} to fetch "
          f"(about {need * 25 // 1024 + 1} MB, {need * a.delay / 60:.0f} min)")
    if need > a.max:
        sys.exit(f"that's more than --max {a.max}: use a smaller radius or fewer zoom levels")
    if not a.yes:
        print("add --yes to fetch them")
        return
    try:
        from PIL import Image          # USGS sends some tiles as JPEG: the device reads PNG
    except ImportError:
        Image = None
    os.makedirs(base, exist_ok=True)
    with open(os.path.join(base, "credit.txt"), "w", encoding="utf-8") as f:
        f.write(CREDIT + "\n")
    done = failed = 0
    for z, x, y in todo:
        path = os.path.join(base, str(z), str(x), f"{y}.png")
        if os.path.exists(path):
            continue
        req = urllib.request.Request(SOURCE.format(z=z, x=x, y=y), headers={"User-Agent": UA})
        try:
            with urllib.request.urlopen(req, timeout=30) as r:
                data = r.read()
        except Exception as e:                       # noqa: BLE001 - keep going, report at the end
            failed += 1
            print(f"  {z}/{x}/{y}: {e}")
            time.sleep(a.delay * 4)
            continue
        if not data.startswith(b"\x89PNG"):
            if Image is None:
                sys.exit("a tile came as JPEG: install Pillow (py -3 -m pip install pillow) and run again")
            im = Image.open(io.BytesIO(data)).convert("RGB")
            buf = io.BytesIO()
            im.save(buf, "PNG", optimize=True)
            data = buf.getvalue()
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as f:
            f.write(data)
        done += 1
        if done % 50 == 0:
            print(f"  {done}/{need}")
        time.sleep(a.delay)
    print(f"fetched {done}, failed {failed}; map in {base}")


if __name__ == "__main__":
    main()
