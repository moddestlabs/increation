#!/usr/bin/env python3
"""
Increation / EatsFilm Whole-Earth Globe Texture Fetcher
Source: NASA Blue Marble Next Generation + Shaded Relief Bathymetry via NASA GIBS (Public Domain)
        Native EPSG:4326 equirectangular tiles (z=4: 20x10 tiles @ 512x512 = 10240x5120),
        composited with clean unshaded land albedo + subtle palette-matched ocean bathymetry,
        then Lanczos-downsampled to an artifact-free 8192x4096 equirectangular globe texture.

Why NASA GIBS EPSG:4326 instead of EOX Sentinel-2 2016 Web Mercator:
- Zero orbital swath striping, exposure seams, or residual cloud streaks
- Native full-globe [-180..+180] x [+90..-90] coverage (zero Web Mercator polar clamping/streaks)
- Public domain (commercial-safe per STYLE.md)
"""

import concurrent.futures
import io
import os
import urllib.request

import numpy as np
from PIL import Image

GIBS_BMNG_URL = (
    "https://gibs.earthdata.nasa.gov/wmts/epsg4326/best/"
    "BlueMarble_NextGeneration/default/500m/{z}/{y}/{x}.jpeg"
)
GIBS_BATHY_URL = (
    "https://gibs.earthdata.nasa.gov/wmts/epsg4326/best/"
    "BlueMarble_ShadedRelief_Bathymetry/default/500m/{z}/{y}/{x}.jpeg"
)
USER_AGENT = "Increation/0.1 (NASA GIBS Public Domain)"

# EPSG:4326 500m TileMatrixSet z=4 -> exact 20x10 grid of 512x512 tiles = 10240x5120
# Covers exactly lon [-180, +180] (18 deg/tile) and lat [+90, -90] (18 deg/tile).
TILE_Z = 4
GRID_W = 20
GRID_H = 10
TILE_PX = 512
OUT_W = 8192
OUT_H = 4096
WEB_OUT_W = 4096
WEB_OUT_H = 2048


def fetch_layer(url_template: str, label: str) -> Image.Image:
    total = GRID_W * GRID_H
    print(f"[Increation World] Fetching {total} NASA GIBS tiles ({label}, z={TILE_Z}, {GRID_W*TILE_PX}x{GRID_H*TILE_PX})...")

    def fetch_tile(pos: tuple[int, int]):
        tx, ty = pos
        url = url_template.format(z=TILE_Z, x=tx, y=ty)
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        with urllib.request.urlopen(req, timeout=30) as resp:
            return tx, ty, Image.open(io.BytesIO(resp.read())).convert("RGB")

    canvas = Image.new("RGB", (GRID_W * TILE_PX, GRID_H * TILE_PX))
    coords = [(tx, ty) for ty in range(GRID_H) for tx in range(GRID_W)]
    with concurrent.futures.ThreadPoolExecutor(max_workers=20) as ex:
        for tx, ty, img in ex.map(fetch_tile, coords):
            canvas.paste(img, (tx * TILE_PX, ty * TILE_PX))
    return canvas


def smoothstep(edge0: float, edge1: float, x: np.ndarray) -> np.ndarray:
    t = np.clip((x - edge0) / (edge1 - edge0), 0.0, 1.0)
    return t * t * (3.0 - 2.0 * t)


def composite_and_grade(bmng_img: Image.Image, bathy_img: Image.Image) -> Image.Image:
    """
    Combine clean unshaded land albedo (BlueMarble_NextGeneration) with subtle,
    palette-matched ocean bathymetry (BlueMarble_ShadedRelief_Bathymetry).
    """
    bmng = np.asarray(bmng_img, dtype=np.float32) / 255.0
    bathy = np.asarray(bathy_img, dtype=np.float32) / 255.0

    # Identify water pixels cleanly using BMNG darkness + Bathymetry strong blue dominance.
    # Using bathy (B - R) avoids 8x8 JPEG chroma-block noise present in BMNG's near-black water
    # (e.g. Caspian Sea, Persian Gulf, Great Lakes).
    rg_max = np.maximum(bmng[:, :, 0], bmng[:, :, 1])
    blue_dom = smoothstep(0.03, 0.11, bathy[:, :, 2] - bathy[:, :, 0])
    ocean_mask = (1.0 - smoothstep(0.055, 0.14, rg_max)) * blue_dom
    ocean_w = ocean_mask[:, :, None]

    # Subtle bathymetry-enhanced ocean graded toward map-explainer palette:
    # deep_sea #0E2230 -> (0.055, 0.133, 0.188), shallows #1F5A5C -> (0.122, 0.353, 0.361)
    # Use bathymetry luminance to drive depth transition without overly neon coastal blues.
    bathy_luma = (
        0.2126 * bathy[:, :, 0]
        + 0.7152 * bathy[:, :, 1]
        + 0.0722 * bathy[:, :, 2]
    )
    depth_t = np.clip((bathy_luma - 0.05) / 0.28, 0.0, 1.0)[:, :, None]

    deep_col = np.array([0.048, 0.095, 0.155], dtype=np.float32)[None, None, :]
    mid_col = np.array([0.085, 0.175, 0.255], dtype=np.float32)[None, None, :]
    shoal_col = np.array([0.135, 0.285, 0.335], dtype=np.float32)[None, None, :]

    ocean_graded = np.where(
        depth_t < 0.5,
        deep_col + (mid_col - deep_col) * (depth_t * 2.0),
        mid_col + (shoal_col - mid_col) * ((depth_t - 0.5) * 2.0),
    )
    # Keep a touch of original bathymetry color variation for natural ridges & shelves
    ocean_final = ocean_graded * 0.72 + bathy * np.array([0.75, 0.88, 0.92], dtype=np.float32)[None, None, :] * 0.28

    # Gentle tonal lift on land albedo so forests and topography stay readable under globe.wgsl
    land_final = np.power(np.clip(bmng, 0.0, 1.0), 0.94)

    out = land_final * (1.0 - ocean_w) + ocean_final * ocean_w
    out_u8 = np.clip(np.rint(out * 255.0), 0, 255).astype(np.uint8)
    return Image.fromarray(out_u8, mode="RGB")


def main() -> int:
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    out_dir = os.path.join(repo_root, "styles", "map-explainer", "assets")
    os.makedirs(out_dir, exist_ok=True)
    out_path = os.path.join(out_dir, "earth_s2_2016.jpg")
    web_out_path = os.path.join(out_dir, "earth_s2_2016_web.jpg")

    bmng_full = fetch_layer(GIBS_BMNG_URL, "BlueMarble_NextGeneration")
    bathy_full = fetch_layer(GIBS_BATHY_URL, "BlueMarble_ShadedRelief_Bathymetry")

    print(f"[Increation World] Resampling {bmng_full.size[0]}x{bmng_full.size[1]} -> {OUT_W}x{OUT_H} (Lanczos)...")
    bmng_ds = bmng_full.resize((OUT_W, OUT_H), Image.Resampling.LANCZOS)
    bathy_ds = bathy_full.resize((OUT_W, OUT_H), Image.Resampling.LANCZOS)

    print("[Increation World] Compositing clean land albedo + subtle palette-matched bathymetry...")
    final_img = composite_and_grade(bmng_ds, bathy_ds)
    final_img.save(out_path, quality=92, optimize=True, progressive=True)

    size_mb = os.path.getsize(out_path) / (1024.0 * 1024.0)
    print(f"[Increation World] Saved {OUT_W}x{OUT_H} native globe texture ({size_mb:.2f} MB) -> {out_path}")

    web_img = final_img.resize((WEB_OUT_W, WEB_OUT_H), Image.Resampling.LANCZOS)
    web_img.save(web_out_path, quality=90, optimize=True, progressive=True)
    web_size_mb = os.path.getsize(web_out_path) / (1024.0 * 1024.0)
    print(f"[Increation World] Saved {WEB_OUT_W}x{WEB_OUT_H} web globe texture ({web_size_mb:.2f} MB) -> {web_out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
