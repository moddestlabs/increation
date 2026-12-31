# Increation

**Increation** is a **true-scale 3D interactive historical map and 4K/60fps documentary video engine** built in C++20 and WebGPU. It lets you traverse the real Earth continuously—from a 1.5 km valley floor to a 12,000 km orbital globe—across a unified timeline spanning Genesis Creation, continental breakup, and recorded Biblical & worldwide history (`3000 BCE – 2026 CE`).

Increation compiles from a single C++20/WGSL codebase to:
- **Native Desktop** (`wgpu-native` + GLFW 3.4) with headless 4K/60fps video & audio export.
- **Zero-DOM WebAssembly + WebGPU** (Emscripten + `emdawnwebgpu`) with full desktop and mobile multi-touch controls, deployed automatically to GitHub Pages.

---

## Core Capabilities

- **Continuous True-Scale Earth (Valley Floor ↔ Orbit):** One camera and one world. Log-space altitude zoom transitions seamlessly between worldwide streaming Web Mercator 3D relief (`TileTerrainPass`, zoom `z2–z11`) and the whole-Earth spherical globe (`GlobePass`) with an atmospheric dissolve between `1,400 km` and `3,400 km`.
- **Worldwide On-Demand Relief & Paleo-Shading:** Streams license-clean AWS Terrarium DEM tiles on background workers (`TileFetcher`) with persistent local disk caching (`data/tile_cache/`). Land is shaded procedurally from true elevation, slope, global climate (`data/earth_global.clim`), and world-locked fractal micro-detail—eliminating modern satellite roads/cities and enabling dynamic sea-level, flora, climate, and primordial Genesis morphing.
- **Hybrid Ordinal + Calendar Timeline (`ChronoTimeline`):** Unifies undated primordial eras (Genesis Creation Days 1–6, Eden/Pangaea, and Pangaea → Modern tectonic breakup), an epistemic prehistoric horizon (`~ ? ~`), approximate ancient dates (`3000–854 BCE`), and synchronized historical dates (`853 BCE` Battle of Qarqar onward) on one continuous axis.
- **Event-Sourced History (`HistoryChronicle` + `ChronicleBridge`):** Evaluates keyframed cities/POIs, multi-stop journeys and trade routes, coarse empire territories, timestamped Biblical & worldwide events, and era-gated terrain mutations live at any year—driving glowing HDR ribbons (`RibbonPass`), altitude-tiered labels (`OverlayPass`), click-to-inspect Chronicle Cards, and `Ctrl+K` fuzzy search.
- **Eatscript Storytelling & Documentary Export:** Embeds the [Eatscript](https://github.com/maddestlabs/eatscript) VM (`ScriptEngine`) for interactive guided tours with `F5` hot-reload (see [stories/exodus_wilderness.eats](file:///c:/git/increation/stories/exodus_wilderness.eats)), looping scripted previews, and deterministic headless 4K/60fps MP4 rendering (`VideoExporter` + `OfflineAudioMixer` + FFmpeg).
- **International Typography on GPU:** FreeType + HarfBuzz (`TextEngine`) shapes UTF-8 Latin, Greek, and right-to-left Hebrew into a dynamic R8 glyph atlas rendered in `OverlayPass`.

---

## Building

> **Note:** On Windows, see [AGENTS.md](file:///c:/git/increation/AGENTS.md) for GPU process safety and manual testing rules.

### Native Desktop (Windows / CMake + `wgpu-native`)

```powershell
# Build Release without auto-launching
.\build.ps1 -NoRun -NoLaunch

# Or build directly with CMake
cmake -B build -S . -DBUILD_TESTING=OFF
cmake --build build --config Release --target increation --parallel
```

- Uses vendored GLFW 3.4, `wgpu-native`, `miniaudio`, `stb_image`, and `nlohmann/json`.
- Fetches FreeType 2.13.3 and HarfBuzz 10.2.0 via CMake `FetchContent`.
- Links sibling `../eatscript` if present, or automatically fetches `maddestlabs/eatscript` via `FetchContent`.

### WebAssembly + WebGPU (Emscripten / GitHub Pages)

Requires Emscripten (`emcc` / `emsdk`) and Ninja:

```powershell
# Compile Zero-DOM WASM + WebGPU bundle into build-web/ without starting a local server
.\build-web.ps1 -NoServe

# Build and serve locally on http://localhost:8080/index.html
.\build-web.ps1 -Port 8080
```

Pushes to `main` automatically build and deploy the WebAssembly bundle via [.github/workflows/pages.yml](file:///c:/git/increation/.github/workflows/pages.yml).

---

## Running & CLI Modes

```powershell
# 1. Interactive Biblical & Ancient World Explorer (default)
.\build\Release\increation.exe

# 2. Interactive Eatscript Guided Tour (Space: pause/next stop, F5: hot-reload)
.\build\Release\increation.exe --script stories/exodus_wilderness.eats

# 3. Continuous Scripted Preview (Eatscript or director timeline.json)
.\build\Release\increation.exe --script stories/exodus_wilderness.eats --preview
.\build\Release\increation.exe --timeline episodes/01_biblical_overview/out/timeline.json --preview

# 4. Headless Deterministic 4K/60fps Video Export (native only)
.\build\Release\increation.exe --script stories/exodus_wilderness.eats --export-video out/exodus --width 3840 --height 2160 --fps 60
```

Optional flags: `--region <dir>`, `--inset <dir>`, `--chronicle <json>`, `--msaa <1|4>`, `--ffmpeg-bin <path>`, `--video-encoder auto|nvenc|amf|qsv|x264`.

---

## Interactive Controls

| Input | Action |
|---|---|
| **Left-Drag** / **1-Finger Drag** | Pan across the map or globe |
| **Right-Drag** (or **Shift + Drag**) | Orbit / tilt camera |
| **Scroll Wheel** / **2-Finger Pinch** | Log-space zoom (`1.5 km` valley floor ↔ `12,000 km` globe) + twist-to-rotate on touch |
| **WASD / Arrows / Q / E / PgUp / PgDn** | Smooth keyboard pan, yaw orbit, and altitude zoom |
| **Click / Tap Pin** | Open click-to-inspect **Chronicle Card** (`Esc` to close) |
| **Bottom Timeline Bar & Era Tabs** | Drag to scrub time; click tabs (`GENESIS`, `FULL`, `PATRIARCH`, `KINGDOMS`, `1ST CENT`) |
| **`Ctrl+K`** or **`Ctrl+P`** | Open fuzzy **Command Palette** (cities, Biblical/world events, journeys, eras, direct years) |
| **`-` / `+`** (or `[` / `]`) | Step year by ±10y (`Shift` for ±1y); **`,` / `.`** steps ±100y |
| **`G`** | Play / pause animated Creation → Pangaea → Modern Continents sequence |
| **`0`** / **`R`** | Jump to 960 BCE (United Monarchy) / Reset camera to Levant overview |
| **`B`** / **`J`** / **`T`** / **`H`** | Toggle Empire borders / Journeys / Tilt-shift DoF / Clean Map HUD |
| **`K`** | Copy current camera + year as a `timeline.json` keyframe snippet to clipboard |
| **`Space`** / **`F5`** | Pause or advance Eatscript guided story / Hot-reload active `.eats` script |

---

## Directory Layout

```text
c:\git\increation\
├── README.md                           # Project overview, build, CLI, and controls
├── BLUEPRINT.md                        # Full v2 true-scale WebGPU & timeline architecture
├── AGENTS.md                           # Manual testing & Windows GPU process safety rules
├── CMakeLists.txt                      # C++20 native & Emscripten WebGPU build
├── build.ps1 / build-web.ps1           # Native & Zero-DOM WASM build scripts
├── include/increation/                 # Zero-GPU core data & chronicle headers
│   ├── geo_types.hpp                   # LatLon, HistoricalYear, BiomeId, CultureStyle, WonderId
│   ├── chrono_timeline.hpp             # Hybrid ordinal (Creation/Pangaea) + calendar axis
│   ├── earth_atlas.hpp                 # Compact binary .dem16 / .clim / .rivers loaders
│   ├── history_chronicle.hpp           # Event-sourced POIs, routes, empires, events, mutations
│   └── chronicle_bridge.hpp            # Bridges HistoryChronicle to GPU passes, HUD & search
├── src/
│   ├── main.cpp                        # Entry point: interactive, preview & video export modes
│   ├── chronicle_bridge.cpp            # Dynamic route/label builder, hit-testing, fuzzy search
│   ├── chrono_timeline.cpp             # Primordial -> tectonic -> calendar state evaluator
│   ├── earth_atlas.cpp / geo_projection.cpp / history_chronicle.cpp
├── engine/
│   ├── core/                           # wgpu_context, map_controller, timeline, video_exporter, audio_mixer
│   ├── render/                         # tile_terrain_pass, tile_fetcher, globe_pass, terrain_pass,
│   │                                   # ribbon_pass, cross_section_pass, postfx_pass, overlay_pass
│   ├── script/                         # script_engine (embedded Eatscript host & story builder)
│   └── text/                           # text_engine (FreeType + HarfBuzz R8 glyph atlas)
├── styles/map-explainer/               # Visual grammar (STYLE.md), WGSL shaders, fonts, Earth texture
├── data/                               # Chronicles (.json), global climate/DEM packs, regional packs
├── stories/                            # Declarative Eatscript tours (exodus_wilderness.eats)
├── episodes/ & director/               # Storyboard -> timeline/narration/MP4 documentary pipeline
├── tools/                              # GIS fetchers & bakers (fetch_region, fetch_world, bake_earth_data)
└── web/                                # Zero-DOM WebGPU canvas host (index.html)
```

---

## Documentation

- **[Architectural Blueprint (`BLUEPRINT.md`)](file:///c:/git/increation/BLUEPRINT.md):** End-to-end v2 architecture—streaming terrain, GPU render pipeline, hybrid Creation-to-Modern timeline, event-sourced chronicle schema, Eatscript engine, and native/WASM deployment.
- **[Visual Style Grammar (`styles/map-explainer/STYLE.md`)](file:///c:/git/increation/styles/map-explainer/STYLE.md):** 3D map-explainer aesthetic, color logic, typography rules, camera grammar, and licensing constraints.
- **[Biblical & Worldwide Timeline Plan (`BIBLICAL_TIMELINE_PLAN.md`)](file:///c:/git/increation/BIBLICAL_TIMELINE_PLAN.md):** Content eras, anchor locales, and historical roadmap.
- **[Agent & Build Safety Rules (`AGENTS.md`)](file:///c:/git/increation/AGENTS.md):** Strict policies regarding manual testing and Windows GPU process safety.
