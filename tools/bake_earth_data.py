#!/usr/bin/env python3
"""
Increation Real-World Earth Data Baker (tools/bake_earth_data.py)

Converts public-domain GIS sources (ETOPO1/GEBCO GeoTIFF, Natural Earth 1:50m/1:110m
land & river GeoJSON) into Increation's compact binary packs:
  - INCRDEM1 (.dem16)  : 16-bit signed elevation & bathymetry raster
  - INCRCLM1 (.clim)   : 2-channel uint8 temperature & moisture climate raster
  - INCRRVR1 (.rivers) : Major river polyline network

Examples:
  # Instant real-world Mediterranean coastlines & rivers from Natural Earth 1:50m (zero deps):
  python tools/bake_earth_data.py --preset mediterranean --fetch-natural-earth --out-dir data

  # Bake from local ETOPO1 GeoTIFF + Natural Earth rivers GeoJSON:
  python tools/bake_earth_data.py --preset mediterranean --dem-tif ETOPO1_Ice_g_geotiff.tif --rivers-geojson ne_50m_rivers_lake_centerlines.geojson --out-dir data
"""

import argparse
import json
import math
import os
import struct
import sys
import urllib.request
from pathlib import Path

PRESETS = {
    "mediterranean": {
        "prefix": "mediterranean",
        "min_lat": 28.0,
        "max_lat": 48.0,
        "min_lon": -10.0,
        "max_lon": 38.0,
        "wrap_lon": False,
        "dem_w": 1024,
        "dem_h": 512,
        "clim_w": 256,
        "clim_h": 128,
    },
    "ancient_near_east": {
        "prefix": "ancient_near_east",
        "min_lat": 20.0,
        "max_lat": 48.0,
        "min_lon": -10.0,
        "max_lon": 56.0,
        "wrap_lon": False,
        "dem_w": 1536,
        "dem_h": 768,
        "clim_w": 384,
        "clim_h": 192,
    },
    "global": {
        "prefix": "earth_global",
        "min_lat": -90.0,
        "max_lat": 90.0,
        "min_lon": -180.0,
        "max_lon": 180.0,
        "wrap_lon": True,
        "dem_w": 4096,
        "dem_h": 2048,
        "clim_w": 1024,
        "clim_h": 512,
    },
}

NE_LAND_URL = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/ne_50m_land.geojson"
NE_RIVERS_URL = "https://raw.githubusercontent.com/nvkelso/natural-earth-vector/master/geojson/ne_50m_rivers_lake_centerlines.geojson"
ETOPO_2022_60S_URL = "https://www.ngdc.noaa.gov/mgg/global/relief/ETOPO2022/data/60s/60s_surface_elev_gtif/ETOPO_2022_v1_60s_N90W180_surface.tif"
GMT_RELIEF_06M_URL = "https://oceania.generic-mapping-tools.org/server/earth/earth_relief/earth_relief_06m_p.grd"


def download_if_missing(url: str, dest: Path) -> Path:
    dest.parent.mkdir(parents=True, exist_ok=True)
    if dest.exists() and dest.stat().st_size > 0:
        print(f"[Baker] Using cached {dest} ({dest.stat().st_size:,} bytes)")
        return dest
    print(f"[Baker] Downloading {url} -> {dest} ...")
    tmp = dest.with_suffix(dest.suffix + ".part")
    req = urllib.request.Request(url, headers={"User-Agent": "IncreationEarthBaker/1.0"})
    with urllib.request.urlopen(req, timeout=120) as resp, open(tmp, "wb") as out:
        total = int(resp.headers.get("Content-Length") or 0)
        done = 0
        last_pct = -1
        while True:
            chunk = resp.read(1024 * 1024)
            if not chunk:
                break
            out.write(chunk)
            done += len(chunk)
            if total > 0:
                pct = int(done * 100 / total)
                if pct >= last_pct + 10:
                    print(f"[Baker]   {pct}% ({done / (1024 * 1024):.1f} / {total / (1024 * 1024):.1f} MB)")
                    last_pct = pct
    tmp.replace(dest)
    print(f"[Baker] Downloaded {dest} ({dest.stat().st_size:,} bytes)")
    return dest


def write_dem16(path: Path, w: int, h: int, bounds: dict, elev_meters) -> None:
    flags = 1 if bounds["wrap_lon"] else 0
    header = struct.pack(
        "<8sIIIdddd",
        b"INCRDEM1",
        w,
        h,
        flags,
        bounds["min_lat"],
        bounds["max_lat"],
        bounds["min_lon"],
        bounds["max_lon"],
    )
    try:
        import numpy as np
        arr = np.asarray(elev_meters, dtype="<i2")
        payload = arr.tobytes()
    except ImportError:
        payload = struct.pack(f"<{len(elev_meters)}h", *elev_meters)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + payload)
    print(f"[Baker] Wrote {path} ({w}x{h}, {len(header) + len(payload):,} bytes)")


def write_clim(path: Path, w: int, h: int, bounds: dict, temp_u8: bytes, moist_u8: bytes) -> None:
    flags = 1 if bounds["wrap_lon"] else 0
    header = struct.pack(
        "<8sIIIdddd",
        b"INCRCLM1",
        w,
        h,
        flags,
        bounds["min_lat"],
        bounds["max_lat"],
        bounds["min_lon"],
        bounds["max_lon"],
    )
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(header + temp_u8 + moist_u8)
    print(f"[Baker] Wrote {path} ({w}x{h}, {len(header) + len(temp_u8) + len(moist_u8):,} bytes)")


def write_rivers(path: Path, rivers: list[dict]) -> None:
    chunks = [struct.pack("<8sII", b"INCRRVR1", len(rivers), 0)]
    for r in rivers:
        id_b = r["id"].encode("utf-8")[:65535]
        name_b = r["name"].encode("utf-8")[:65535]
        wps = r["waypoints"]
        chunks.append(struct.pack("<H", len(id_b)) + id_b)
        chunks.append(struct.pack("<H", len(name_b)) + name_b)
        chunks.append(struct.pack("<fI", float(r["width"]), len(wps)))
        for lat, lon in wps:
            chunks.append(struct.pack("<ff", float(lat), float(lon)))
    data = b"".join(chunks)
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data)
    print(f"[Baker] Wrote {path} ({len(rivers)} rivers, {len(data):,} bytes)")


def bake_dem_from_grd(grd_path: Path, w: int, h: int, bounds: dict):
    """Loads GMT/GEBCO/SRTM15+ NetCDF4/HDF5 .grd file via h5py+numpy and resamples to (h, w) int16 meters."""
    print(f"[Baker] Reading NetCDF4/HDF5 grid {grd_path} -> {w}x{h} ...")
    import h5py
    import numpy as np
    from PIL import Image

    with h5py.File(grd_path, "r") as f:
        # Locate elevation dataset (GMT uses 'z'; GEBCO uses 'elevation')
        z_key = "z" if "z" in f else ("elevation" if "elevation" in f else None)
        if z_key is None:
            raise RuntimeError(f"Could not find 'z' or 'elevation' dataset in {grd_path}; keys={list(f.keys())}")
        ds = f[z_key]
        raw = ds[...].astype(np.float32)
        scale = float(ds.attrs.get("scale_factor", 1.0))
        offset = float(ds.attrs.get("add_offset", 0.0))
        if scale != 1.0 or offset != 0.0:
            raw = raw * scale + offset

        # Check latitude axis orientation: GMT grids are typically South-to-North (-90..+90),
        # whereas INCRDEM1 is North-to-South (+90..-90). Flip vertically if lat increases with row index.
        lat_key = "lat" if "lat" in f else ("y" if "y" in f else None)
        src_min_lat, src_max_lat = -90.0, 90.0
        src_min_lon, src_max_lon = -180.0, 180.0
        if lat_key is not None:
            lats = np.asarray(f[lat_key][...], dtype=np.float64)
            if lats.size >= 2 and lats[0] < lats[-1]:
                raw = raw[::-1, :]
            src_min_lat = float(min(lats[0], lats[-1]))
            src_max_lat = float(max(lats[0], lats[-1]))
            # Expand by half-pixel for pixel-registered grids so extent hits [-90, 90]
            if lats.size >= 2:
                dlat = abs(float(lats[1] - lats[0]))
                if src_min_lat > -90.0 and abs(src_min_lat + 90.0 - 0.5 * dlat) < dlat:
                    src_min_lat, src_max_lat = -90.0, 90.0
        lon_key = "lon" if "lon" in f else ("x" if "x" in f else None)
        if lon_key is not None:
            lons = np.asarray(f[lon_key][...], dtype=np.float64)
            src_min_lon = float(min(lons[0], lons[-1]))
            src_max_lon = float(max(lons[0], lons[-1]))
            if lons.size >= 2:
                dlon = abs(float(lons[1] - lons[0]))
                if src_min_lon > -180.0 and abs(src_min_lon + 180.0 - 0.5 * dlon) < dlon:
                    src_min_lon, src_max_lon = -180.0, 180.0

    src_h, src_w = raw.shape
    print(
        f"[Baker]   Grid size={src_w}x{src_h}, extent=({src_min_lat:.2f}..{src_max_lat:.2f}, "
        f"{src_min_lon:.2f}..{src_max_lon:.2f}), raw min={float(np.nanmin(raw)):.1f}m, max={float(np.nanmax(raw)):.1f}m"
    )

    lon_span = max(1e-6, src_max_lon - src_min_lon)
    lat_span = max(1e-6, src_max_lat - src_min_lat)
    x0 = max(0, int(math.floor((bounds["min_lon"] - src_min_lon) / lon_span * src_w)))
    x1 = min(src_w, int(math.ceil((bounds["max_lon"] - src_min_lon) / lon_span * src_w)))
    y0 = max(0, int(math.floor((src_max_lat - bounds["max_lat"]) / lat_span * src_h)))
    y1 = min(src_h, int(math.ceil((src_max_lat - bounds["min_lat"]) / lat_span * src_h)))
    sub = raw[y0:y1, x0:x1]

    img = Image.fromarray(sub, mode="F")
    resized = img.resize((w, h), resample=Image.Resampling.BILINEAR)
    arr = np.asarray(resized, dtype=np.float32)
    arr = np.nan_to_num(arr, nan=0.0, posinf=9000.0, neginf=-11000.0)
    out = np.clip(np.rint(arr), -11000, 9000).astype("<i2")
    print(
        f"[Baker]   Resampled DEM stats: min={int(out.min())}m, max={int(out.max())}m, "
        f"land={(out > 0).mean() * 100.0:.1f}%"
    )
    return out


def bake_dem_from_geotiff(tif_path: Path, w: int, h: int, bounds: dict):
    """Loads ETOPO/GEBCO/SRTM GeoTIFF via rasterio or Pillow+NumPy and resamples to (h, w) int16 meters."""
    print(f"[Baker] Reading GeoTIFF {tif_path} -> {w}x{h} ...")
    try:
        import rasterio
        from rasterio.enums import Resampling
        from rasterio.windows import from_bounds
        import numpy as np

        with rasterio.open(tif_path) as src:
            win = from_bounds(
                bounds["min_lon"],
                bounds["min_lat"],
                bounds["max_lon"],
                bounds["max_lat"],
                src.transform,
            )
            arr = src.read(1, window=win, out_shape=(h, w), resampling=Resampling.bilinear)
            arr = np.nan_to_num(arr, nan=0.0, posinf=9000.0, neginf=-11000.0)
            return np.clip(np.rint(arr), -11000, 9000).astype("<i2")
    except ImportError:
        pass

    try:
        import numpy as np
        from PIL import Image
    except ImportError as exc:
        raise RuntimeError(
            "Either rasterio or Pillow+numpy is required for --dem-tif"
        ) from exc

    Image.MAX_IMAGE_PIXELS = None
    with Image.open(tif_path) as img:
        src_w, src_h = img.size
        # Detect GeoTIFF georeference tags (ModelPixelScaleTag=33550, ModelTiepointTag=33922) if present
        src_min_lon, src_max_lon = -180.0, 180.0
        src_min_lat, src_max_lat = -90.0, 90.0
        tags = getattr(img, "tag_v2", None)
        if tags is not None and 33550 in tags and 33922 in tags:
            scale = tags[33550]
            tie = tags[33922]
            if len(scale) >= 2 and len(tie) >= 6:
                px_w = float(scale[0])
                px_h = float(scale[1])
                origin_lon = float(tie[3]) - float(tie[0]) * px_w
                origin_lat = float(tie[4]) + float(tie[1]) * px_h
                src_min_lon = origin_lon
                src_max_lon = origin_lon + src_w * px_w
                src_max_lat = origin_lat
                src_min_lat = origin_lat - src_h * px_h

        print(
            f"[Baker]   GeoTIFF size={src_w}x{src_h}, mode={img.mode}, "
            f"extent=({src_min_lat:.2f}..{src_max_lat:.2f}, {src_min_lon:.2f}..{src_max_lon:.2f})"
        )

        # Compute crop box in source pixel coordinates
        lon_span = max(1e-6, src_max_lon - src_min_lon)
        lat_span = max(1e-6, src_max_lat - src_min_lat)
        x0 = max(0, int(math.floor((bounds["min_lon"] - src_min_lon) / lon_span * src_w)))
        x1 = min(src_w, int(math.ceil((bounds["max_lon"] - src_min_lon) / lon_span * src_w)))
        y0 = max(0, int(math.floor((src_max_lat - bounds["max_lat"]) / lat_span * src_h)))
        y1 = min(src_h, int(math.ceil((src_max_lat - bounds["min_lat"]) / lat_span * src_h)))

        if x0 != 0 or y0 != 0 or x1 != src_w or y1 != src_h:
            img = img.crop((x0, y0, x1, y1))

        # Pillow resize supports float32 ('F') cleanly with bilinear filtering
        if img.mode not in ("F",):
            img = img.convert("F")
        resized = img.resize((w, h), resample=Image.Resampling.BILINEAR)
        arr = np.asarray(resized, dtype=np.float32)
        arr = np.nan_to_num(arr, nan=0.0, posinf=9000.0, neginf=-11000.0)
        out = np.clip(np.rint(arr), -11000, 9000).astype("<i2")
        print(
            f"[Baker]   Resampled DEM stats: min={int(out.min())}m, max={int(out.max())}m, "
            f"land={(out > 0).mean() * 100.0:.1f}%"
        )
        return out


def _iter_rings(geojson_data: dict):
    for feat in geojson_data.get("features", []):
        geom = feat.get("geometry") or {}
        gtype = geom.get("type")
        coords = geom.get("coordinates") or []
        if gtype == "Polygon":
            if coords:
                yield coords[0]
        elif gtype == "MultiPolygon":
            for poly in coords:
                if poly:
                    yield poly[0]


def bake_dem_from_land_geojson(geojson_path: Path, w: int, h: int, bounds: dict) -> list[int]:
    """Pure-Python scanline polygon rasterizer + coarse distance relief from Natural Earth Land GeoJSON."""
    print(f"[Baker] Rasterizing land polygons from {geojson_path} ({w}x{h}) ...")
    data = json.loads(geojson_path.read_text(encoding="utf-8"))

    min_lat, max_lat = bounds["min_lat"], bounds["max_lat"]
    min_lon, max_lon = bounds["min_lon"], bounds["max_lon"]
    lat_span = max_lat - min_lat
    lon_span = max_lon - min_lon

    # Pre-filter rings intersecting bounding box
    rings = []
    for ring in _iter_rings(data):
        if len(ring) < 3:
            continue
        r_min_lon = min(pt[0] for pt in ring)
        r_max_lon = max(pt[0] for pt in ring)
        r_min_lat = min(pt[1] for pt in ring)
        r_max_lat = max(pt[1] for pt in ring)
        if r_max_lon < min_lon or r_min_lon > max_lon or r_max_lat < min_lat or r_min_lat > max_lat:
            continue
        rings.append(ring)

    land_mask = bytearray(w * h)

    for y in range(h):
        lat = max_lat - (y + 0.5) / h * lat_span
        xs = []
        for ring in rings:
            n = len(ring)
            x0, y0 = ring[-1][0], ring[-1][1]
            for i in range(n):
                x1, y1 = ring[i][0], ring[i][1]
                if (y0 > lat) != (y1 > lat):
                    t = (lat - y0) / (y1 - y0)
                    ix_lon = x0 + t * (x1 - x0)
                    xs.append(ix_lon)
                x0, y0 = x1, y1
        if not xs:
            continue
        xs.sort()
        row_off = y * w
        for k in range(0, len(xs) - 1, 2):
            a_lon = max(min_lon, xs[k])
            b_lon = min(max_lon, xs[k + 1])
            if b_lon <= a_lon:
                continue
            ix0 = max(0, int((a_lon - min_lon) / lon_span * w))
            ix1 = min(w, int(math.ceil((b_lon - min_lon) / lon_span * w)))
            for x in range(ix0, ix1):
                land_mask[row_off + x] = 1

    # 2-pass Manhattan distance transform for smooth coastal shelves & inland topography
    INF = 9999
    dist_land = [0 if land_mask[i] == 0 else INF for i in range(w * h)]
    dist_sea = [0 if land_mask[i] == 1 else INF for i in range(w * h)]

    for y in range(h):
        row = y * w
        for x in range(w):
            i = row + x
            if x > 0:
                if dist_land[i - 1] + 1 < dist_land[i]:
                    dist_land[i] = dist_land[i - 1] + 1
                if dist_sea[i - 1] + 1 < dist_sea[i]:
                    dist_sea[i] = dist_sea[i - 1] + 1
            if y > 0:
                if dist_land[i - w] + 1 < dist_land[i]:
                    dist_land[i] = dist_land[i - w] + 1
                if dist_sea[i - w] + 1 < dist_sea[i]:
                    dist_sea[i] = dist_sea[i - w] + 1

    for y in range(h - 1, -1, -1):
        row = y * w
        for x in range(w - 1, -1, -1):
            i = row + x
            if x + 1 < w:
                if dist_land[i + 1] + 1 < dist_land[i]:
                    dist_land[i] = dist_land[i + 1] + 1
                if dist_sea[i + 1] + 1 < dist_sea[i]:
                    dist_sea[i] = dist_sea[i + 1] + 1
            if y + 1 < h:
                if dist_land[i + w] + 1 < dist_land[i]:
                    dist_land[i] = dist_land[i + w] + 1
                if dist_sea[i + w] + 1 < dist_sea[i]:
                    dist_sea[i] = dist_sea[i + w] + 1

    # Major real-world mountain ranges & volcanic peaks (lat0, lon0, lat1, lon1, radius_deg, peak_m)
    mountain_chains = [
        (45.6, 6.2, 47.0, 15.2, 1.35, 3100.0),    # The Alps
        (42.9, -1.8, 42.4, 3.1, 0.75, 2200.0),    # Pyrenees
        (44.4, 9.6, 40.2, 15.8, 0.85, 1650.0),    # Apennines (Italy spine)
        (31.2, -8.5, 35.8, 7.5, 1.25, 2100.0),    # Atlas Mountains (North Africa)
        (43.8, 16.5, 39.2, 22.4, 1.05, 1950.0),   # Dinaric Alps & Pindus (Greece)
        (37.2, 29.0, 38.2, 38.5, 1.15, 2350.0),   # Taurus Mountains (Anatolia)
        (41.0, 32.0, 40.8, 41.5, 0.95, 2000.0),   # Pontic Mountains
        (43.5, 40.5, 41.2, 48.5, 1.25, 3400.0),   # Caucasus Mountains
        (39.70, 44.30, 39.70, 44.30, 0.55, 3600.0),  # Mount Ararat
        (37.5, 43.5, 29.5, 52.5, 1.45, 2850.0),   # Zagros Mountains (Persia / Elam)
        (36.2, 49.5, 35.8, 55.5, 0.95, 2600.0),   # Alborz Mountains (Northern Iran)
        (33.3, 35.6, 34.6, 36.2, 0.55, 1950.0),   # Mount Lebanon & Mount Hermon
        (31.5, 35.0, 32.8, 35.3, 0.42, 950.0),    # Judean & Samarian Hill Country
        (28.54, 33.97, 28.54, 33.97, 0.48, 2285.0),  # Mount Sinai (Jabal Musa / Sinai Massif)
        (27.5, 36.5, 21.0, 40.8, 0.95, 1750.0),   # Hijaz / Midian Mountains (Arabia)
        (40.82, 14.43, 40.82, 14.43, 0.28, 1280.0),  # Mount Vesuvius (above Pompeii!)
        (37.75, 15.00, 37.75, 15.00, 0.35, 2600.0),  # Mount Etna (Sicily)
    ]

    def ridge_boost(lat: float, lon: float) -> float:
        boost = 0.0
        for lat0, lon0, lat1, lon1, rad, amp in mountain_chains:
            dx = lon1 - lon0
            dy = lat1 - lat0
            len_sq = dx * dx + dy * dy
            if len_sq > 1e-6:
                t = max(0.0, min(1.0, ((lon - lon0) * dx + (lat - lat0) * dy) / len_sq))
            else:
                t = 0.0
            q_lon = lon0 + dx * t
            q_lat = lat0 + dy * t
            d_sq = ((lon - q_lon) ** 2) * 0.65 + (lat - q_lat) ** 2
            if d_sq < (rad * 3.0) ** 2:
                boost += amp * math.exp(-d_sq / (rad * rad))
        return boost

    elev = [0] * (w * h)
    for y in range(h):
        lat = max_lat - (y + 0.5) / h * lat_span
        row = y * w
        for x in range(w):
            i = row + x
            if land_mask[i]:
                lon = min_lon + (x + 0.5) / w * lon_span
                d = min(dist_land[i], 36)
                base_h = 30.0 + d * 24.0 + ridge_boost(lat, lon)
                elev[i] = int(min(4200, base_h))
            else:
                d = min(dist_sea[i], 35)
                elev[i] = int(max(-3200, -30 - d * 75))
    return elev


def bake_climate_grid(w: int, h: int, bounds: dict) -> tuple[bytes, bytes]:
    """Synthesizes global/regional temperature & moisture climate belts for biome classification."""
    min_lat, max_lat = bounds["min_lat"], bounds["max_lat"]
    min_lon, max_lon = bounds["min_lon"], bounds["max_lon"]

    try:
        import numpy as np

        lat_1d = np.linspace(max_lat, min_lat, h, dtype=np.float32)
        lon_1d = np.linspace(min_lon, max_lon, w, dtype=np.float32)
        lon, lat = np.meshgrid(lon_1d, lat_1d)
        abs_lat = np.abs(lat)

        # Base latitude temperature (equator ~0.95, poles ~0.04)
        t01 = np.clip(1.02 - (abs_lat / 80.0) ** 1.08, 0.03, 0.97)
        # Gulf Stream warmth in Western/Northern Europe
        t01 = np.clip(
            t01 + 0.08 * np.exp(-(((lat - 54.0) / 14.0) ** 2 + ((lon - 2.0) / 18.0) ** 2)),
            0.03,
            0.97,
        )

        # Base moisture: equatorial ITCZ peak + subtropical dry belt + mid-latitude temperate belt
        itcz = 0.28 * np.exp(-((abs_lat / 12.0) ** 2))
        dry_belt = 0.42 * np.exp(-(((abs_lat - 25.0) / 9.5) ** 2))
        m01 = 0.56 + itcz - dry_belt

        def add_gauss(field, c_lat, c_lon, r_lat, r_lon, amp):
            return field + amp * np.exp(-(((lat - c_lat) / r_lat) ** 2 + ((lon - c_lon) / r_lon) ** 2))

        # Major arid deserts & steppes
        m01 = add_gauss(m01, 23.0, 12.0, 9.0, 24.0, -0.28)     # Sahara
        m01 = add_gauss(m01, 24.0, 46.0, 8.0, 12.0, -0.26)     # Arabia
        m01 = add_gauss(m01, 41.0, 92.0, 7.5, 22.0, -0.34)     # Gobi / Taklamakan
        m01 = add_gauss(m01, 42.0, 62.0, 7.5, 14.0, -0.24)     # Kyzylkum / Central Asian steppe
        m01 = add_gauss(m01, -24.0, 134.0, 8.0, 16.0, -0.30)   # Australian Outback
        m01 = add_gauss(m01, -23.0, 21.0, 7.0, 8.0, -0.22)     # Kalahari / Namib
        m01 = add_gauss(m01, -22.0, -69.0, 8.0, 4.5, -0.32)    # Atacama
        m01 = add_gauss(m01, 33.0, -112.0, 8.0, 9.0, -0.26)    # Sonoran / Mojave / Great Basin

        # Major lush tropical & monsoon belts
        m01 = add_gauss(m01, -3.0, -62.0, 10.0, 16.0, +0.26)   # Amazon Basin
        m01 = add_gauss(m01, 0.0, 22.0, 7.5, 11.0, +0.24)      # Congo Basin
        m01 = add_gauss(m01, 14.0, 102.0, 12.0, 18.0, +0.24)   # SE Asia / Maritime Continent
        m01 = add_gauss(m01, 22.0, 82.0, 9.0, 10.0, +0.22)     # Indian Monsoon / Ganges
        m01 = add_gauss(m01, 31.0, 114.0, 8.0, 12.0, +0.24)    # Yangtze & Yellow River Plains
        m01 = add_gauss(m01, 18.0, -93.0, 6.0, 8.0, +0.22)     # Mesoamerica / Gulf Coast (Olmec/Maya)
        m01 = add_gauss(m01, 51.0, 6.0, 9.0, 18.0, +0.16)      # Temperate Western/Central Europe
        m01 = add_gauss(m01, 38.0, -86.0, 10.0, 14.0, +0.18)   # Eastern North America / Mississippi

        # Fertile river corridors in the Ancient Near East & South Asia
        nile_mask = (lat >= 18.0) & (lat <= 32.0) & (lon >= 29.5) & (lon <= 33.2)
        nile_axis = np.where(lat > 27.0, 31.2, 32.6)
        d_nile = np.abs(lon - nile_axis)
        m01 = np.where(nile_mask & (d_nile < 1.6), np.maximum(m01, 0.64 - 0.16 * d_nile), m01)

        levant_mask = (lat >= 31.0) & (lat <= 37.5) & (lon >= 34.5) & (lon <= 37.0)
        m01 = np.where(levant_mask, np.maximum(m01, 0.54), m01)

        meso_mask = (lat >= 30.0) & (lat <= 37.5) & (lon >= 38.5) & (lon <= 48.0)
        meso_axis = 39.0 + (37.5 - lat) * 1.15
        d_meso = np.abs(lon - meso_axis)
        m01 = np.where(meso_mask & (d_meso < 2.6), np.maximum(m01, 0.58 - 0.12 * d_meso), m01)

        indus_mask = (lat >= 24.0) & (lat <= 32.5) & (lon >= 67.0) & (lon <= 74.0)
        indus_axis = 68.0 + (lat - 24.0) * 0.65
        d_indus = np.abs(lon - indus_axis)
        m01 = np.where(indus_mask & (d_indus < 2.2), np.maximum(m01, 0.55 - 0.12 * d_indus), m01)

        m01 = np.clip(m01, 0.05, 0.92)
        temp_u8 = (t01 * 255.0).astype(np.uint8).tobytes()
        moist_u8 = (m01 * 255.0).astype(np.uint8).tobytes()
        return temp_u8, moist_u8
    except ImportError:
        pass

    temp = bytearray(w * h)
    moist = bytearray(w * h)
    for y in range(h):
        lat = max_lat - (y / max(1, h - 1)) * (max_lat - min_lat)
        abs_lat = abs(lat)
        for x in range(w):
            lon = min_lon + (x / max(1, w - 1)) * (max_lon - min_lon)
            t01 = max(0.05, min(0.96, 1.0 - (abs_lat / 82.0)))
            dry_belt = math.exp(-((abs_lat - 25.0) / 9.5) ** 2)
            m01 = max(0.08, min(0.85, 0.58 - 0.44 * dry_belt))
            temp[y * w + x] = int(t01 * 255.0)
            moist[y * w + x] = int(m01 * 255.0)
    return bytes(temp), bytes(moist)


def bake_rivers_from_geojson(geojson_path: Path, bounds: dict) -> list[dict]:
    data = json.loads(geojson_path.read_text(encoding="utf-8"))
    min_lat, max_lat = bounds["min_lat"], bounds["max_lat"]
    min_lon, max_lon = bounds["min_lon"], bounds["max_lon"]
    is_global = bool(bounds.get("wrap_lon", False))

    major_wide_names = {
        "nile", "amazon", "amazonas", "tigris", "euphrates", "yangtze", "chang jiang",
        "yellow", "huang he", "indus", "ganges", "danube", "rhine", "mississippi",
        "congo", "mekong", "volga", "niger", "zambezi", "parana", "ob", "yenisey", "lena"
    }

    rivers = []
    idx = 0
    for feat in data.get("features", []):
        props = feat.get("properties") or {}
        name = str(props.get("name") or props.get("NAME") or f"river_{idx}")
        name_l = name.lower()
        base_width = 2.4 if any(k in name_l for k in major_wide_names) else 1.5
        geom = feat.get("geometry") or {}
        gtype = geom.get("type")
        coords = geom.get("coordinates") or []

        lines = []
        if gtype == "LineString":
            lines.append(coords)
        elif gtype == "MultiLineString":
            lines.extend(coords)

        for line in lines:
            # Split across antimeridian jumps (> 180 deg lon) and bounding box exits
            current: list[tuple[float, float]] = []
            for pt in line:
                lon_v, lat_v = float(pt[0]), float(pt[1])
                in_box = (
                    (min_lat - 1.0) <= lat_v <= (max_lat + 1.0)
                    and (is_global or ((min_lon - 1.0) <= lon_v <= (max_lon + 1.0)))
                )
                if not in_box:
                    if len(current) >= 2:
                        rivers.append({"id": f"ne_river_{idx}", "name": name, "width": base_width, "waypoints": current})
                        idx += 1
                    current = []
                    continue
                if current and abs(lon_v - current[-1][1]) > 180.0:
                    if len(current) >= 2:
                        rivers.append({"id": f"ne_river_{idx}", "name": name, "width": base_width, "waypoints": current})
                        idx += 1
                    current = [(lat_v, lon_v)]
                else:
                    current.append((lat_v, lon_v))
            if len(current) >= 2:
                rivers.append({"id": f"ne_river_{idx}", "name": name, "width": base_width, "waypoints": current})
                idx += 1
    return rivers


def main() -> int:
    ap = argparse.ArgumentParser(description="Bake real-world GIS datasets into Increation binary packs.")
    ap.add_argument("--preset", choices=list(PRESETS.keys()), default="global")
    ap.add_argument("--out-dir", type=Path, default=Path("data"))
    ap.add_argument("--cache-dir", type=Path, default=Path("data/gis_cache"))
    ap.add_argument("--dem-tif", type=Path, default=None, help="ETOPO1/ETOPO2022/GEBCO GeoTIFF file")
    ap.add_argument("--dem-grd", type=Path, default=None, help="GMT/GEBCO/SRTM15+ NetCDF4/HDF5 .grd file")
    ap.add_argument("--land-geojson", type=Path, default=None, help="Natural Earth land GeoJSON")
    ap.add_argument("--rivers-geojson", type=Path, default=None, help="Natural Earth rivers GeoJSON")
    ap.add_argument(
        "--fetch-gmt-relief",
        action="store_true",
        help="Download public-domain GMT SRTM15+/GEBCO 6-arcmin global elevation & bathymetry (.grd, ~8 MB)",
    )
    ap.add_argument(
        "--fetch-etopo",
        action="store_true",
        help="Download public-domain NOAA ETOPO 2022 60s global elevation & bathymetry GeoTIFF automatically",
    )
    ap.add_argument(
        "--fetch-natural-earth",
        action="store_true",
        help="Download public-domain Natural Earth 1:50m land & rivers GeoJSON automatically",
    )
    args = ap.parse_args()

    cfg = PRESETS[args.preset]
    prefix = cfg["prefix"]

    dem_tif = args.dem_tif
    dem_grd = args.dem_grd
    land_path = args.land_geojson
    rivers_path = args.rivers_geojson
    if args.fetch_gmt_relief and dem_grd is None and dem_tif is None:
        dem_grd = download_if_missing(
            GMT_RELIEF_06M_URL,
            args.cache_dir / "earth_relief_06m_p.grd",
        )
    if args.fetch_etopo and dem_tif is None and dem_grd is None:
        dem_tif = download_if_missing(
            ETOPO_2022_60S_URL,
            args.cache_dir / "ETOPO_2022_v1_60s_N90W180_surface.tif",
        )
    if args.fetch_natural_earth:
        if dem_tif is None and dem_grd is None and land_path is None:
            land_path = download_if_missing(NE_LAND_URL, args.cache_dir / "ne_50m_land.geojson")
        if rivers_path is None:
            rivers_path = download_if_missing(NE_RIVERS_URL, args.cache_dir / "ne_50m_rivers_lake_centerlines.geojson")

    if dem_grd is not None:
        elev = bake_dem_from_grd(dem_grd, cfg["dem_w"], cfg["dem_h"], cfg)
        write_dem16(args.out_dir / f"{prefix}.dem16", cfg["dem_w"], cfg["dem_h"], cfg, elev)
    elif dem_tif is not None:
        elev = bake_dem_from_geotiff(dem_tif, cfg["dem_w"], cfg["dem_h"], cfg)
        write_dem16(args.out_dir / f"{prefix}.dem16", cfg["dem_w"], cfg["dem_h"], cfg, elev)
    elif land_path is not None:
        elev = bake_dem_from_land_geojson(land_path, cfg["dem_w"], cfg["dem_h"], cfg)
        write_dem16(args.out_dir / f"{prefix}.dem16", cfg["dem_w"], cfg["dem_h"], cfg, elev)
    else:
        print("[Baker] No --dem-grd/--dem-tif/--fetch-gmt-relief/--fetch-etopo or --land-geojson specified; skipping .dem16.")

    temp_u8, moist_u8 = bake_climate_grid(cfg["clim_w"], cfg["clim_h"], cfg)
    write_clim(args.out_dir / f"{prefix}.clim", cfg["clim_w"], cfg["clim_h"], cfg, temp_u8, moist_u8)

    if rivers_path is not None:
        rivers = bake_rivers_from_geojson(rivers_path, cfg)
        write_rivers(args.out_dir / f"{prefix}.rivers", rivers)
    else:
        print("[Baker] No --rivers-geojson/--fetch-natural-earth specified; skipping .rivers.")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
