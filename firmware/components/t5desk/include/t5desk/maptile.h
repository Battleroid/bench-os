#pragma once
/* Web Mercator tile maths for the Mesh map and its downloader (XYZ tiles, 256 px). */
#include <math.h>
#include <stdint.h>

#define MAPS_DIR "/sd/maps/usgs-topo"
#define MAPS_URL "https://basemap.nationalmap.gov/arcgis/rest/services/USGSTopo/MapServer/tile/%d/%d/%d"   /* z, y, x */
#define MAPS_CREDIT "Map: U.S. Geological Survey, National Geospatial Program"
#define MAPS_TILE_KB 25          /* a typical tile, for estimates */
#define MAPS_MAX_TILES 25000     /* one download at most */

/* an area: north-west and south-east corners, and the zoom levels to fetch */
typedef struct { double north, west, south, east; int zmin, zmax; } map_area_t;

static inline void map_tile_xy(double lat, double lon, int z, int *x, int *y)
{
    int n = 1 << z;
    if (lat > 85.05) lat = 85.05;
    if (lat < -85.05) lat = -85.05;
    double lr = lat * M_PI / 180.0;
    int tx = (int)((lon + 180.0) / 360.0 * n), ty = (int)((1.0 - log(tan(lr) + 1.0 / cos(lr)) / M_PI) / 2.0 * n);
    *x = tx < 0 ? 0 : tx >= n ? n - 1 : tx;
    *y = ty < 0 ? 0 : ty >= n ? n - 1 : ty;
}
/* the tile ranges of an area at zoom z */
static inline void map_area_range(const map_area_t *a, int z, int *x1, int *y1, int *x2, int *y2)
{
    map_tile_xy(a->north, a->west, z, x1, y1);
    map_tile_xy(a->south, a->east, z, x2, y2);
}
static inline uint32_t map_area_tiles(const map_area_t *a)
{
    uint32_t n = 0;
    for (int z = a->zmin; z <= a->zmax; z++) {
        int x1, y1, x2, y2;
        map_area_range(a, z, &x1, &y1, &x2, &y2);
        n += (uint32_t)(x2 - x1 + 1) * (uint32_t)(y2 - y1 + 1);
    }
    return n;
}
/* a square around a point, radius_km each way */
static inline map_area_t map_area_around(double lat, double lon, double radius_km, int zmin, int zmax)
{
    double dlat = radius_km / 110.57, c = cos(lat * M_PI / 180.0);
    double dlon = radius_km / (111.32 * (c < 0.05 ? 0.05 : c));
    return (map_area_t){ lat + dlat, lon - dlon, lat - dlat, lon + dlon, zmin, zmax };
}
