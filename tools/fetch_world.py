#!/usr/bin/env python3
"""
EatsFilm Whole-Earth Globe Texture Fetcher (EOX Sentinel-2 Cloudless 2016, CC BY 4.0)
Fetches z=4 tiles (16x16 = 256 tiles -> 4096x4096) and reprojects with smooth bilinear
interpolation to a crisp 4096x2048 equirectangular Earth mosaic for GlobePass (STYLE.md §2).
"""

import concurrent.futures
import io
import math
import os
import urllib.request

import numpy as np
from PIL import Image

EOX_S2_2016_URL = "https://tiles.maps.eox.at/wmts/1.0.0/s2cloudless_3857/default/g/{z}/{y}/{x}.jpg"
USER_AGENT = "EatsFilm/0.1 (CC-BY-4.0 compliant)"


def main() -> int:
    repo_root = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
    out_dir = os.path.join(repo_root, "styles", "map-explainer", "assets")
    os.makedirs(out_dir, exist_ok=True)
    out_path = os.path.join(out_dir, "earth_s2_2016.jpg")

    z = 4
    n = 1 << z  # 16x16 = 256 tiles -> 4096x4096
    print(f"[EatsFilm World] Fetching {n}x{n} EOX Sentinel-2 2016 tiles (z={z}, 4096x2048 output)...")

    def fetch(pos: tuple[int, int]):
        tx, ty = pos
        url = EOX_S2_2016_URL.format(z=z, x=tx, y=ty)
        req = urllib.request.Request(url, headers={"User-Agent": USER_AGENT})
        with urllib.request.urlopen(req, timeout=30) as resp:
            return tx, ty, Image.open(io.BytesIO(resp.read())).convert("RGB")

    merc = Image.new("RGB", (n * 256, n * 256))
    coords = [(tx, ty) for ty in range(n) for tx in range(n)]
    with concurrent.futures.ThreadPoolExecutor(max_workers=16) as ex:
        for tx, ty, img in ex.map(fetch, coords):
            merc.paste(img, (tx * 256, ty * 256))

    # Smooth bilinear vertical reprojection: Web Mercator (4096x4096) -> Equirectangular (4096x2048)
    merc_arr = np.asarray(merc, dtype=np.float32)
    mh, mw, _ = merc_arr.shape
    out_w, out_h = mw, mw // 2

    y_idx = np.arange(out_h, dtype=np.float64)
    lat_rad = (0.5 - (y_idx + 0.5) / out_h) * math.pi
    lat_rad = np.clip(lat_rad, -math.radians(85.0511), math.radians(85.0511))
    merc_v = (1.0 - np.log(np.tan(lat_rad) + 1.0 / np.cos(lat_rad)) / math.pi) * 0.5
    src_yf = np.clip(merc_v * (mh - 1), 0.0, float(mh - 1))

    y0 = np.floor(src_yf).astype(np.int32)
    y1 = np.minimum(y0 + 1, mh - 1)
    wy = (src_yf - y0).astype(np.float32)[:, None, None]

    equi = merc_arr[y0, :, :] * (1.0 - wy) + merc_arr[y1, :, :] * wy
    equi_u8 = np.clip(np.rint(equi), 0, 255).astype(np.uint8)
    Image.fromarray(equi_u8, mode="RGB").save(out_path, quality=94)
    print(f"[EatsFilm World] Saved {out_w}x{out_h} crisp equirectangular globe texture -> {out_path}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
