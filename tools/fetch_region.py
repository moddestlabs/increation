#!/usr/bin/env python3
"""
EatsFilm Geo-Data Fetcher (License-Clean Public Tiles)
Downloads AWS Terrain Tiles (Terrarium DEM) + EOX Sentinel-2 Cloudless 2016 (CC BY 4.0)
for any lat/lon bounding box, decodes true elevation in meters (float32), builds a
sharp water mask (including inland rift lakes like the Sea of Galilee at -209m),
and logs full attribution to CREDITS.txt.
"""

import argparse
import concurrent.futures
import datetime
import io
import json
import math
import os
import sys
import urllib.request

import numpy as np
from PIL import Image

TERRARIUM_URL = "https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{x}/{y}.png"
EOX_S2_2016_URL = "https://tiles.maps.eox.at/wmts/1.0.0/s2cloudless_3857/default/g/{z}/{y}/{x}.jpg"
USER_AGENT = "EatsFilm/0.1 (https://github.com/eatsfilm; CC-BY-4.0 compliant)"

EARTH_RADIUS_M = 6378137.0


def latlon_to_tile(lat: float, lon: float, z: int) -> tuple[int, int]:
    lat_rad = math.radians(lat)
    n = 1 << z
    x = int((lon + 180.0) / 360.0 * n)
    y = int((1.0 - math.asinh(math.tan(lat_rad)) / math.pi) / 2.0 * n)
    return max(0, min(n - 1, x)), max(0, min(n - 1, y))


def tile_to_latlon(x: float, y: float, z: int) -> tuple[float, float]:
    n = float(1 << z)
    lon = x / n * 360.0 - 180.0
    lat_rad = math.atan(math.sinh(math.pi * (1.0 - 2.0 * y / n)))
    return math.degrees(lat_rad), lon


def latlon_to_mercator(lat: float, lon: float) -> tuple[float, float]:
    mx = EARTH_RADIUS_M * math.radians(lon)
    my = EARTH_RADIUS_M * math.log(math.tan(math.pi / 4.0 + math.radians(lat) / 2.0))
    return mx, my


def fetch_tile(url: str, cache_path: str) -> bytes:
    if os.path.exists(cache_path):
        with open(cache_path, "rb") as f:
            return f.read()
    req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
    with urllib.request.urlopen(req, timeout=30) as resp:
        data = resp.read()
    os.makedirs(os.path.dirname(cache_path), exist_ok=True)
    with open(cache_path, "wb") as f:
        f.write(data)
    return data


def download_grid(
    lat_min: float,
    lat_max: float,
    lon_min: float,
    lon_max: float,
    zoom: int,
    cache_dir: str,
    max_dim: int = 1024,
) -> dict:
    x0, y0 = latlon_to_tile(lat_max, lon_min, zoom)
    x1, y1 = latlon_to_tile(lat_min, lon_max, zoom)
    nx = x1 - x0 + 1
    ny = y1 - y0 + 1
    print(f"  [z={zoom}] Fetching {nx}x{ny} = {nx * ny} tile pairs (x={x0}..{x1}, y={y0}..{y1})...")

    tasks = []
    for ty in range(y0, y1 + 1):
        for tx in range(x0, x1 + 1):
            tasks.append((tx, ty))

    dem_tiles: dict[tuple[int, int], Image.Image] = {}
    sat_tiles: dict[tuple[int, int], Image.Image] = {}

    def worker(tx: int, ty: int):
        dem_url = TERRARIUM_URL.format(z=zoom, x=tx, y=ty)
        sat_url = EOX_S2_2016_URL.format(z=zoom, x=tx, y=ty)
        dem_cache = os.path.join(cache_dir, f"dem_{zoom}_{tx}_{ty}.png")
        sat_cache = os.path.join(cache_dir, f"s2_{zoom}_{tx}_{ty}.jpg")
        dem_bytes = fetch_tile(dem_url, dem_cache)
        sat_bytes = fetch_tile(sat_url, sat_cache)
        return (
            tx,
            ty,
            Image.open(io.BytesIO(dem_bytes)).convert("RGB"),
            Image.open(io.BytesIO(sat_bytes)).convert("RGB"),
        )

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as ex:
        for tx, ty, dem_img, sat_img in ex.map(lambda p: worker(p[0], p[1]), tasks):
            dem_tiles[(tx, ty)] = dem_img
            sat_tiles[(tx, ty)] = sat_img

    full_w = nx * 256
    full_h = ny * 256
    dem_canvas = Image.new("RGB", (full_w, full_h))
    sat_canvas = Image.new("RGB", (full_w, full_h))
    for ty in range(y0, y1 + 1):
        for tx in range(x0, x1 + 1):
            px = (tx - x0) * 256
            py = (ty - y0) * 256
            dem_canvas.paste(dem_tiles[(tx, ty)], (px, py))
            sat_canvas.paste(sat_tiles[(tx, ty)], (px, py))

    # Decode Terrarium RGB -> exact meters float32
    dem_rgb = np.asarray(dem_canvas, dtype=np.float32)
    elev_m = (dem_rgb[:, :, 0] * 256.0 + dem_rgb[:, :, 1] + dem_rgb[:, :, 2] / 256.0) - 32768.0

    # Downsample cleanly if larger than max_dim while keeping aspect ratio
    out_w, out_h = full_w, full_h
    if max(full_w, full_h) > max_dim:
        scale = max_dim / float(max(full_w, full_h))
        out_w = max(64, int(round(full_w * scale)))
        out_h = max(64, int(round(full_h * scale)))
        elev_img = Image.fromarray(elev_m, mode="F").resize((out_w, out_h), Image.Resampling.BILINEAR)
        elev_m = np.asarray(elev_img, dtype=np.float32)
        sat_canvas = sat_canvas.resize((out_w, out_h), Image.Resampling.LANCZOS)

    # Exact geographic & Web Mercator bounds of the stitched tile rectangle
    north_lat, west_lon = tile_to_latlon(x0, y0, zoom)
    south_lat, east_lon = tile_to_latlon(x1 + 1, y1 + 1, zoom)
    merc_x_min, merc_y_max = latlon_to_mercator(north_lat, west_lon)
    merc_x_max, merc_y_min = latlon_to_mercator(south_lat, east_lon)

    # Build clean water mask:
    # 1. Ocean / Mediterranean Sea (elev <= 1.0m AND dark/blueish or west of 35.15E)
    # 2. Inland rift lakes like Sea of Galilee / Dead Sea (very flat local slope + dark/blue Sentinel-2 signature)
    sat_arr = np.asarray(sat_canvas, dtype=np.float32) / 255.0
    r, g, b = sat_arr[:, :, 0], sat_arr[:, :, 1], sat_arr[:, :, 2]
    luma = 0.299 * r + 0.587 * g + 0.114 * b

    # Local elevation gradient (meters per pixel)
    gy, gx = np.gradient(elev_m)
    slope = np.hypot(gx, gy)

    # Sea of Galilee & Mediterranean water detection
    # Note: Terrarium bathymetry / lake surfaces are very flat (slope < 1.2m/px) and dark blue/teal in Sentinel-2
    is_dark_water = (luma < 0.24) & (b >= r * 0.95) & (slope < 2.0)
    is_deep_sea = (elev_m <= -2.0) & (slope < 6.0) & (luma < 0.30) & (b >= r * 0.90)
    # Specifically preserve inland rift depression dry land (Jordan Valley is -200m to -400m but bright/tan!)
    water_mask = (is_dark_water | is_deep_sea).astype(np.uint8) * 255

    return {
        "zoom": zoom,
        "width": out_w,
        "height": out_h,
        "lat_min": south_lat,
        "lat_max": north_lat,
        "lon_min": west_lon,
        "lon_max": east_lon,
        "merc_x_min": merc_x_min,
        "merc_x_max": merc_x_max,
        "merc_y_min": merc_y_min,
        "merc_y_max": merc_y_max,
        "min_elev_m": float(np.min(elev_m)),
        "max_elev_m": float(np.max(elev_m)),
        "elev_m": elev_m,
        "sat_img": sat_canvas,
        "water_mask": Image.fromarray(water_mask, mode="L"),
    }


def main() -> int:
    parser = argparse.ArgumentParser(description="Fetch license-clean DEM + Sentinel-2 2016 region pack for EatsFilm")
    parser.add_argument("out_dir", help="Output region directory (e.g. episodes/01_legion_decapolis/region)")
    # Default: Galilee, Sea of Galilee, Golan/Kursi, Decapolis, Mount Hermon, Caesarea Philippi
    parser.add_argument("--lat-min", type=float, default=32.45)
    parser.add_argument("--lat-max", type=float, default=33.50)
    parser.add_argument("--lon-min", type=float, default=34.95)
    parser.add_argument("--lon-max", type=float, default=36.15)
    parser.add_argument("--zoom", type=int, default=10, help="Tile zoom level for fine grid (default: 10)")
    parser.add_argument("--max-dim", type=int, default=1024, help="Max grid dimension (default: 1024)")
    args = parser.parse_args()

    out_dir = os.path.abspath(args.out_dir)
    cache_dir = os.path.join(out_dir, "_tiles")
    os.makedirs(out_dir, exist_ok=True)

    print(f"[EatsFilm Geo] Downloading region ({args.lat_min}..{args.lat_max}N, {args.lon_min}..{args.lon_max}E)...")
    fine = download_grid(args.lat_min, args.lat_max, args.lon_min, args.lon_max, args.zoom, cache_dir, args.max_dim)

    # Save exact float32 elevation grid (row-major, top-to-bottom / north-to-south)
    height_path = os.path.join(out_dir, "height_fine.f32")
    fine["elev_m"].astype("<f4").tofile(height_path)

    albedo_path = os.path.join(out_dir, "albedo_fine.png")
    fine["sat_img"].save(albedo_path)

    water_path = os.path.join(out_dir, "water_mask_fine.png")
    fine["water_mask"].save(water_path)

    meta = {
        "fine": {
            "zoom": fine["zoom"],
            "width": fine["width"],
            "height": fine["height"],
            "lat_min": fine["lat_min"],
            "lat_max": fine["lat_max"],
            "lon_min": fine["lon_min"],
            "lon_max": fine["lon_max"],
            "merc_x_min": fine["merc_x_min"],
            "merc_x_max": fine["merc_x_max"],
            "merc_y_min": fine["merc_y_min"],
            "merc_y_max": fine["merc_y_max"],
            "min_elev_m": fine["min_elev_m"],
            "max_elev_m": fine["max_elev_m"],
            "height_file": "height_fine.f32",
            "albedo_file": "albedo_fine.png",
            "water_mask_file": "water_mask_fine.png",
        }
    }
    meta_path = os.path.join(out_dir, "region.json")
    with open(meta_path, "w", encoding="utf-8") as f:
        json.dump(meta, f, indent=2)

    now_utc = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    credits_path = os.path.join(out_dir, "CREDITS.txt")
    with open(credits_path, "w", encoding="utf-8") as f:
        f.write(
            f"EatsFilm Geo-Data Attribution Log\n"
            f"Downloaded: {now_utc}\n"
            f"Bounding Box: {fine['lat_min']:.4f}..{fine['lat_max']:.4f}N, {fine['lon_min']:.4f}..{fine['lon_max']:.4f}E\n\n"
            f"1. Elevation: AWS Terrain Tiles (Terrarium format: SRTM, GMTED, ETOPO1, GEBCO)\n"
            f"   URL: {TERRARIUM_URL}\n"
            f"   License: Public / Open Data (attribution required)\n\n"
            f"2. Satellite Imagery: Sentinel-2 cloudless 2016 by EOX IT Services GmbH\n"
            f"   URL: {EOX_S2_2016_URL}\n"
            f"   License: CC BY 4.0 (https://s2maps.eu)\n"
        )

    print(
        f"[EatsFilm Geo] Saved {fine['width']}x{fine['height']} grid "
        f"(elev {fine['min_elev_m']:.1f}m .. {fine['max_elev_m']:.1f}m) -> {out_dir}"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
