# Increation: Architectural Blueprint (`BLUEPRINT.md`)

> **Vision:** A true-scale, 3D interactive historical map and 4K/60fps documentary engine built in C++20 and WebGPU. One camera descends seamlessly from full-Earth orbit to any valley on the planet, while a unified timeline sweeps continuously from Genesis Creation and continental breakup through ancient Biblical and worldwide history into the modern era.

---

## 1. Architectural Shift (v1 Tabletop → v2 True-Scale WebGPU Engine)

Increation originally prototyped as a 2.5D tabletop bridge over an external engine. It has since been rebuilt from the ground up as a **self-contained C++20 / WebGPU engine** with zero external engine dependencies:

1. **One Camera, One True-Scale World:** Instead of fixed regional tabletops, `MapController` operates in real geographic coordinates `(lat, lon, altitudeM, pitch, yaw)` with log-space altitude zoom from **`1.5 km`** (valley floor) to **`12,000 km`** (full-Earth orbit). Between `1,400 km` and `3,400 km`, the camera automatically dissolves between the flat streaming terrain and the 3D spherical globe.
2. **Real Elevation + Procedural Historical Surface:** Rather than relying on modern satellite imagery full of highways and modern cities, `TileTerrainPass` streams real worldwide elevation/bathymetry (AWS Terrarium DEM tiles, `z2–z11`) and shades the surface procedurally from true height, slope, global climate (`.clim`), and world-locked fractal micro-detail. That lets shaders modulate sea level, moisture, vegetation, and primordial land emergence live in real time.
3. **Dual-Target Native + Zero-DOM WebGPU:** The same C++20 engine and WGSL shaders compile to both native Windows (`wgpu-native` + GLFW 3.4, with headless 4K/60fps video export) and Zero-DOM WebAssembly (`emcc` + `emdawnwebgpu`, with mobile multi-touch gestures and GitHub Pages deployment).
4. **Interactive Explorer + Documentary Director:** The same render pipeline powers three modes: interactive exploration, Eatscript-driven guided tours (`--script`), and deterministic offline 4K/60fps MP4 rendering (`--export-video`).

---

## 2. High-Level System Architecture

```
┌──────────────────────────────────────────────────────────────────────────────┐
│                        INCREATION v2 ARCHITECTURE                            │
├──────────────────────────────────────────────────────────────────────────────┤
│  Presentation & Entry (src/main.cpp, web/index.html)                         │
│   • Interactive Explorer (Desktop mouse/kb + WASM mobile multi-touch)        │
│   • Scripted Preview (--preview)  |  Headless 4K/60fps Export (native only)  │
├──────────────────────────────┬───────────────────────────────────────────────┤
│  Zero-GPU Core Library       │  Scripting & Documentary Pipeline             │
│  (increation_core)           │   • ScriptEngine (embedded Eatscript VM)      │
│   • ChronoTimeline (hybrid   │     - story.* / chronicle.* / cam.* / ui.*    │
│     ordinal + calendar axis) │     - Live hooks + F5 hot-reload              │
│   • HistoryChronicle (event- │   • Timeline (keyframed camera, year, beats,  │
│     sourced JSON database)   │     routes, labels, cards, cross-sections)    │
│   • EarthAtlas (.dem16,      │   • VideoExporter + OfflineAudioMixer (FFmpeg │
│     .clim, .rivers loaders)  │     + miniaudio, native only)                 │
│   • ChronicleBridge (routes, │   • director/ (build_timeline, export_mp4)    │
│     labels, cards, Ctrl+K)   │                                               │
├──────────────────────────────┴───────────────────────────────────────────────┤
│  WebGPU Render Engine (increation_engine — wgpu-native / emdawnwebgpu)       │
│   1. TileTerrainPass + TileFetcher  (Streaming z2–z11 DEM + paleo shading)   │
│      └─ or TerrainPass (+ nested inset) + CrossSectionPass (static regions)  │
│   2. RibbonPass       (HDR glowing journeys, trade routes, empire borders)   │
│   3. GlobePass        (3D Earth sphere, atmosphere, Genesis/Pangaea morph)   │
│   4. PostFxPass       (RGBA16Float HDR -> bloom, tilt-shift DoF, warm grade) │
│   5. OverlayPass + TextEngine (FreeType + HarfBuzz R8 atlas, HUD & UI)       │
└──────────────────────────────────────────────────────────────────────────────┘
```

---

## 3. Core Libraries & Data Model (`increation_core`)

`increation_core` is a static C++20 library with **zero GPU dependencies**, cleanly separating historical/geographic logic from rendering.

### 3.1 Hybrid Ordinal + Calendar Timeline (`ChronoTimeline`)
To represent primordial Creation, continental breakup, undated prehistory, approximate ancient dates, and synchronized calendar dates honestly on one continuous timeline without inventing false dates, `ChronoTimeline` ([`include/increation/chrono_timeline.hpp`](file:///c:/git/increation/include/increation/chrono_timeline.hpp)) maps a continuous `orderKey` into epistemic phases:

| `orderKey` Range | Phase | `DatePrecision` | Visual / Shader Effect (`GenesisRenderState`) |
|---|---|---|---|
| `[0, 600)` | Genesis Creation Days 1–6 (100 units/day) | `Primordial` (undated) | Modulates `lightFactor`, `skyClear`, `landEmergence`, `floraFactor`, `celestialFactor` |
| `[600, 750)` | Eden & Unified Landmass (Pangaea) | `Primordial` | `tectonicProgress = 0.0` (supercontinent layout) |
| `[750, 950)` | Continental Breakup | `Primordial` | `tectonicProgress` animates `0.0 → 1.0` (Pangaea → Modern Earth) |
| `[950, 1000)` | Unknown Prehistoric Horizon (`~ ? ~`) | `UnknownSpan` | Bridges undated prehistory to the calendar floor |
| `[1000, 3147)` | `3000 BCE – 854 BCE` (1 unit = 1 year) | `Approximate` | Displayed as `"c. 2100 BCE"` with uncertainty |
| `[3147, 6026]` | `853 BCE` (Battle of Qarqar) – `2026 CE` | `Anchored` | Synchronized calendar dates (`853 BCE`, `70 CE`, etc.) |

The interactive timeline bar exposes 5 era-zoom ranges (`GENESIS`, `FULL`, `PATRIARCH`, `KINGDOMS`, `1ST CENT`) via `ChronicleBridge::eraZoomRange()`, keeping fine-grained scrubbing comfortable across both 3,000-year spans and 1st-century CE events.

### 3.2 Event-Sourced History (`HistoryChronicle`)
History is never baked as per-century map snapshots. [`HistoryChronicle`](file:///c:/git/increation/include/increation/history_chronicle.hpp) loads a single JSON chronicle (default: [`data/biblical_world_chronicle.json`](file:///c:/git/increation/data/biblical_world_chronicle.json)) and evaluates a `WorldEpochSnapshot` live at any `HistoricalYear`:

- **`HistoricalPoi`:** Fixed `(lat, lon)` + deterministic `seed` + chronologically sorted `PoiKeyframe` entries (`year`, `name`, `subtitle`, `tier`, `culture`, `wonder`, `scriptureRef`, `historicalNote`). Evaluating at `year` selects the latest keyframe with `kf.year <= year`.
- **`TradeRouteEdge`:** Temporal routes and multi-stop journeys (`fromPoiId`, `toPoiId`, optional `waypointPoiIds`, `startYear`, `endYear`, `isMaritime`, `isRoyalHighway`, `isJourney`, `scriptureRef`, `historicalNote`).
- **`EmpireTerritory`:** Coarse 10–40 vertex boundary polygons active over `[startYear, endYear]` with banner color, anchor, and `CultureStyle`.
- **`HistoricalEvent`:** Timestamped Biblical or contemporaneous worldwide anchor events (`year`, optional `endYear`, `region`, `location`, `poiId`, `scriptureRef`, `summary`, `isWorldwide`).
- **`HistoricalTerrainMutation`:** Era-gated physical mutations (`CarveCanal`, `VolcanicBlight`, `LandReclaim`, `FloodBasin`) triggered at `year >= triggerYear`.

### 3.3 `ChronicleBridge`
[`ChronicleBridge`](file:///c:/git/increation/include/increation/chronicle_bridge.hpp) translates evaluated `WorldEpochSnapshot` + `ChronoPoint` state into live GPU primitives and UI interactions:
- Emits `MapRoute` entries (amber glowing journeys, cased trade routes, dashed empire borders) for `RibbonPass`.
- Emits altitude-tiered `MapLabel` entries (cities, regions, empire banners) for `OverlayPass`.
- Performs screen-space POI hit-testing on both the streaming terrain and the 3D globe to open click-to-inspect **Chronicle Cards**.
- Powers the `Ctrl+K` / `Ctrl+P` **Command Palette** with fuzzy scoring across cities, events, journeys, era tabs, primordial milestones, and direct year parsing.

### 3.4 Compact Binary Earth Packs (`EarthAtlas`)
[`EarthAtlas`](file:///c:/git/increation/include/increation/earth_atlas.hpp) provides compact binary loaders (`INCRDEM1` `.dem16`, `INCRCLM1` `.clim`, `INCRRVR1` `.rivers`) baked by [`tools/bake_earth_data.py`](file:///c:/git/increation/tools/bake_earth_data.py):
- `data/earth_global.dem16` feeds `GlobePass` relief and tectonic warping.
- `data/earth_global.clim` (temperature + moisture raster) feeds `TileTerrainPass` procedural biome shading worldwide.

---

## 4. WebGPU Rendering Pipeline (`increation_engine`)

All 3D passes render into a 4× MSAA `RGBA16Float` HDR buffer managed by `PostFxPass`, then resolve through tone-mapping and bloom before crisp 2D typography and HUD elements are drawn on top.

### Pass 1: Worldwide Streaming Terrain (`TileTerrainPass` + `TileFetcher`)
- **Slippy-Tile Quadtree (`z2 – z11`):** Selects optimal Web Mercator zoom level from camera altitude and renders up to 64 visible tiles per frame via 256-byte dynamic uniform offsets, keeping up to 96 decoded GPU tiles in an LRU cache.
- **Asynchronous `TileFetcher`:** Downloads AWS Terrarium DEM PNG tiles on background worker threads via native **WinHTTP** (Windows) or **Emscripten Fetch** (WASM), decodes 256×256 `float32` elevations + R8 water/inland-lake masks, and persists raw tiles under `data/tile_cache/`.
- **Camera-Centered Coordinates:** Computes local world coordinates in kilometers (`+X` East, `+Y` Up, `+Z` South) centered on the camera with seamless 360° longitude wrapping—preventing float32 jitter even at 1.5 km altitude anywhere on Earth.
- **Procedural Historical Shading (`tile_terrain.wgsl`):** Shades land from true elevation, slope normals, global climate texture, and world-locked fractal micro-detail; shades water by true bathymetric depth (teal shallows → deep navy); modulates surface appearance live from `GenesisRenderState` / `EpochParams` (sea level, moisture, flora, light, sky clarity, land emergence).

### Pass 1 (Alternative): Static Regional Terrain & Cross-Sections (`TerrainPass` + `CrossSectionPass`)
- When launched with `--region` / `--inset` packs (generated by [`tools/fetch_region.py`](file:///c:/git/increation/tools/fetch_region.py) from AWS Terrarium DEM + CC BY 4.0 EOX Sentinel-2 2016 imagery), `TerrainPass` runs a compute-shader shadow bake (`shadow_bake.wgsl`) for shimmer-free low-sun relief shadows and supports nested high-resolution insets (`renderAsInset` with depth sharing and cutout margin).
- `CrossSectionPass` (`cross_section.wgsl`) animates a terrain clip plane that sweeps away one side of the map to expose a vertical geological/bathymetric profile wall.

### Pass 2: Glowing Data Layer (`RibbonPass`)
- Renders routes, Biblical journeys, trade lanes, and empire borders in two sub-passes (`ribbon.wgsl`):
  1. **Dark chart casing** (normal blending) so lines stay legible over bright desert terrain.
  2. **Additive HDR glow** (un-tonemapped amber/teal/gold core) that selectively triggers bloom in `PostFxPass`.
- Width dynamically clamps to `max(realWidthKm, minScreenPixels)` per vertex so routes stay legible from orbit while preserving true width up close. Supports draw-on reveal, travelling head markers, flowing pulses, and dashed styling.

### Pass 3: Whole-Earth Globe (`GlobePass`)
- Renders the full Earth sphere (`globe.wgsl`) using NASA GIBS Blue Marble equirectangular imagery (fetched by [`tools/fetch_world.py`](file:///c:/git/increation/tools/fetch_world.py)) combined with `data/earth_global.dem16`, a Fresnel atmosphere rim, and a starfield.
- Driven by `GenesisRenderState`: animates Creation Days 1–6 (primordial darkness → light → waters/expanse → dry land & flora → sun/stars) and continuous Pangaea → Modern continental plate drift.
- Matches the flat map camera mathematically so `globeBlend ∈ [0, 1]` dissolves smoothly between terrain and globe.

### Pass 4: HDR Post-Processing (`PostFxPass`)
- Resolves the `RGBA16Float` scene buffer (`postfx.wgsl`) with selective bloom on glowing ribbons/beacons, altitude- and pitch-aware tilt-shift depth-of-field, warm documentary color grading, and subtle vignette.

### Pass 5: Typography & Zero-DOM HUD (`OverlayPass` + `TextEngine`)
- **`TextEngine`:** Uses **FreeType 2.13.3** + **HarfBuzz 10.2.0** for full UTF-8 script/direction shaping (Latin, Greek, and RTL Hebrew) with em-tracking, rasterizing glyphs on demand into a `2048×2048` R8 atlas.
- **`OverlayPass` (`overlay2d.wgsl`):** Projects all world pins and altitude-tiered map labels through a single world → screen projection per frame, and draws all interactive chrome directly on the WebGPU canvas (zero HTML DOM UI):
  - Top year/era badge & telemetry bar
  - Bottom draggable timeline scrubber with era-zoom tabs, `~3000 BCE` horizon marker, and `853 BCE` Qarqar anchor marker
  - Click-to-inspect Chronicle Cards, `Ctrl+K` Command Palette, story subtitles, pause prompts, and toast notifications

---

## 5. Embedded Eatscript VM (`ScriptEngine`) & Documentary Pipeline

### 5.1 Eatscript Integration (`engine/script/script_engine.hpp`)
Increation embeds the decoupled **Eatscript** VM (`../eatscript` or `FetchContent` from `maddestlabs/eatscript`) to author both interactive guided tours and deterministic video scripts without recompiling C++:
- **Story / Director API:** Cursor-based timeline builder (`story.title`, `story.set_year`, `story.fly_to`, `story.travel`, `story.orbit`, `story.pin`, `story.card`, `story.subtitle`, `story.wait`, `story.pause`, `chronicle.load`). Populates `increation::Timeline` directly so any `.eats` file works identically in guided interactive mode, `--preview`, and `--export-video`.
- **Live Interactive Hooks:** Optional callbacks (`on_year_change`, `on_select_poi`, `on_frame`) with `F5` hot-reload during live exploration.
- **Example:** [`stories/exodus_wilderness.eats`](file:///c:/git/increation/stories/exodus_wilderness.eats) walks through Israel's 40-year wilderness journey (`1446–1406 BCE`) with animated routes, orbits at Mount Sinai and Mount Nebo, scripture cards, and interactive pause stops.

### 5.2 Offline 4K/60fps Video & Audio Pipeline (Native)
- **`VideoExporter` + `OfflineAudioMixer`:** Renders frames deterministically to an offscreen WebGPU target, reads back pixels, mixes scheduled audio clips via `miniaudio` at 48 kHz, and pipes frames to FFmpeg (`nvenc`, `amf`, `qsv`, `videotoolbox`, or `x264`).
- **`director/` Tooling:** [`director/build_timeline.py`](file:///c:/git/increation/director/build_timeline.py) compiles episode `storyboard.json` files (e.g., [`episodes/01_biblical_overview/storyboard.json`](file:///c:/git/increation/episodes/01_biblical_overview/storyboard.json)) into deterministic `timeline.json`, cached ElevenLabs narration, `captions.srt`, and YouTube `chapters.txt`; [`director/export_mp4.py`](file:///c:/git/increation/director/export_mp4.py) drives headless rendering and two-pass `-14 LUFS` loudness normalization.

---

## 6. Zero-DOM WebAssembly & Mobile Touch Architecture

The Emscripten build (`build-web.ps1` and [`.github/workflows/pages.yml`](file:///c:/git/increation/.github/workflows/pages.yml)) compiles the entire engine with `-O3 -msimd128 --use-port=emdawnwebgpu` and preloads only the minimal runtime bundle:
- WGSL shaders (`styles/map-explainer/shaders/*.wgsl`)
- Fonts (`BarlowCondensed-SemiBold.ttf`, `NotoSans-Regular.ttf`)
- Web-sized Earth globe texture (`earth_s2_2016_web.jpg`)
- Global climate grid (`data/earth_global.clim`)
- Primary chronicle (`data/biblical_world_chronicle.json`) and story scripts (`stories/*.eats`)

All high-resolution DEM relief tiles stream on demand over CORS via Emscripten Fetch. [`web/index.html`](file:///c:/git/increation/web/index.html) is a minimal full-viewport WebGPU canvas shell with zero DOM UI chrome, while `src/main.cpp` registers native Emscripten touch callbacks for 1-finger pan/tap, timeline bar scrubbing, and 2-finger pinch-zoom + twist-orbit with proper DPR scaling.

---

## 7. Data Attribution & Licensing

All real-world datasets follow the license-clean rules in [`styles/map-explainer/STYLE.md`](file:///c:/git/increation/styles/map-explainer/STYLE.md):
- **Elevation / Bathymetry:** AWS Terrain Tiles (Terrarium DEM — SRTM, GMTED, ETOPO1, GEBCO; free with attribution).
- **Whole-Earth Globe Imagery:** NASA Blue Marble Next Generation & Shaded Relief Bathymetry via NASA GIBS (Public Domain).
- **Optional Static Regional Imagery:** EOX Sentinel-2 Cloudless **2016** release (CC BY 4.0).
- **Vector Coastlines & Rivers (`.dem16` / `.rivers` baker):** Natural Earth 1:50m (Public Domain).
- **Fonts:** Barlow Condensed & Noto Sans (SIL Open Font License).
