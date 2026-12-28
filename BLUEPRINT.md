# Increation: Architectural Blueprint & Minimal Earth-History Data Schema (`BLUEPRINT.md`)

> **Vision:** An immersive, 2.5D "Living Cartography" exploration of **the real world throughout human history**, built on the [Eatscharted](file:///c:/git/eatscharted/BLUEPRINT.md) rendering and procedural cartography paradigm. Players walk, sail, and traverse an antique hand-inked 2.5D tabletop Earth where coastlines, empires, cities, wonders, and trade routes evolve continuously as you scrub or travel through time.

---

## 1. The Core Problem & Why Living Cartography Solves It

Simulating the real Earth in a photorealistic 3D engine requires petabytes of satellite imagery, LiDAR elevation meshes, and building footprints—and still fails to represent past eras where no satellite data exists.

**Increation** flips the problem by leaning into **Eatscharted's Living Cartography aesthetic**:
1. **Macro-Cartographic Abstraction:** On an antique 2.5D parchment map, players expect iconic coastlines, mountain hachures, major rivers, cased trade highways, watercolor empire washes, and miniature 2.5D `InkCanvas` standees—not every modern street corner.
2. **Macro Real Data + Micro Procedural Synthesis:** Real-world data provides only the **recognizable skeleton** (~10–20 MB total for the entire planet across history). Deterministic procedural generation fills every chunk with ink-wash forests, coastal coves, rocky outcrops, rural hamlets, and local encounters.
3. **Event-Sourced History (No Per-Era Snapshots):** History is never stored as separate maps per century. It is stored as **Base Earth + Temporal Intervals** evaluated live against `currentYear`.

---

## 2. Minimal 4-Layer Earth Data Stack (~10–20 MB Total)

```
┌────────────────────────────────────────────────────────────────────────────┐
│                   INCREATION LAYERED EARTH-HISTORY STACK                   │
├────────────────────────────────────────────────────────────────────────────┤
│ Layer 4: Procedural Micro-Detail (0 bytes GIS)                             │
│   • Deterministic per-chunk forests, rocks, rural hamlets, NPC hooks       │
│   • Fractal coastline jitter & concentric ink water-lining                 │
├────────────────────────────────────────────────────────────────────────────┤
│ Layer 3: Event-Sourced History Chronicle (~1–3 MB)                         │
│   • Keyframed HistoricalPoi lifespans (cities, wonders, battle sites)      │
│   • Temporal TradeRouteEdge graph (auto-routed via A* over terrain)        │
│   • Coarse EmpireTerritory polygons / Voronoi cultural influence           │
│   • Year-gated .eats physical mutations (canals, eruptions, reclamation)   │
├────────────────────────────────────────────────────────────────────────────┤
│ Layer 2: Major Hydrography & Coarse Climate (~1 MB)                        │
│   • ~300–500 major river polylines (Natural Earth 1:50m / 1:110m)          │
│   • 1024×512 (temperature, moisture) climate grid + Paleo-Climate curves   │
├────────────────────────────────────────────────────────────────────────────┤
│ Layer 1: Global Elevation & Bathymetry Raster (~4–8 MB)                    │
│   • 4096×2048 16-bit signed elevation/bathymetry (downsampled ETOPO1/GEBCO)│
│   • Modulated by historical sea_level(year) for Ice Age / Holocene shifts  │
└────────────────────────────────────────────────────────────────────────────┘
```

### Layer 1: Global Elevation & Bathymetry (`EarthDemGrid`)
- **Format:** `4096 × 2048` 16-bit signed integer grid (10 km/px at the equator), compressed to ~4–8 MB.
- **Runtime Enhancement:** Bilinearly sampled elevation is combined with deterministic multi-octave FBM noise and coastline midpoint perturbation so close-up shorelines exhibit organic coves, bays, and peninsulas rather than blurry raster pixels.
- **Paleo Sea-Level Shift:** Shifting `seaLevelMeters` by `-120m` (Last Glacial Maximum, ~20,000 BCE) automatically exposes **Doggerland**, **Beringia**, and **Sundaland** with zero extra map assets.

### Layer 2: Coarse Climate & Major Rivers
- **Climate (`1024 × 512`, 2 channels: `temperature`, `moisture`):** Maps directly onto Eatscharted's `BiomeId` (`LushMeadow`, `DeciduousWoodland`, `TaigaPines`, `AridSteppe`, `BadlandsCanyon`, `AlpinePeak`, `SnowyTundra`, `GlacialIce`).
- **Climate Epoch Modulators:** Lightweight regional delta curves adjust moisture/temperature by era (e.g., *African Humid Period / Green Sahara* from 9000–3500 BCE, *Medieval Warm Period*, *Little Ice Age*).
- **Major Rivers (`MajorRiverNetwork`):** Only major named rivers (~300–500 polylines) are stored explicitly as `RiverSegment` splines. Minor tributaries are generated procedurally downhill along the DEM gradient.

### Layer 3: Event-Sourced History (`HistoryChronicle`)
Instead of baking maps for every year, every historical entity has a `[startYear, endYear]` interval and/or a small list of keyframes:

1. **`HistoricalPoi`:**
   - Fixed `(lat, lon)` coordinate, deterministic `seed`, and a sorted array of `PoiKeyframe` entries (`year`, `name`, `subtitle`, `tier`, `culture`, `wonderId`).
   - Evaluating at `currentYear` selects the latest keyframe with `kf.year <= currentYear` (or hides the POI if `currentYear < foundedYear`).
   - Swapping `currentYear` seamlessly morphs a site from *unsettled wilderness* → *tribal hamlet* → *imperial capital with Wonder standee* → *ruined monument*.
2. **`TradeRouteEdge`:**
   - Stored purely as `(fromPoiId, toPoiId, startYear, endYear, isMaritime, isRoyalHighway)`.
   - Actual spline paths are computed via slope-weighted A\* (land) or coastal bathymetry A\* (sea) and cached—zero hand-authored road coordinates required.
3. **`EmpireTerritory`:**
   - Coarse 12–40 vertex polygons (or Voronoi influence centers) active over `[startYear, endYear]`.
   - Drives watercolor parchment tinting, dashed border ink lines, curved calligraphic realm banners (`"IMPERIUM ROMANUM"`), and the default `CultureStyle` of procedural filler hamlets inside its borders.
4. **`HistoricalTerrainMutation`:**
   - Rare, iconic physical alterations (Pompeii 79 CE ash/blight, Suez Canal 1869 CE, Panama Canal 1914 CE, Zuiderzee reclamation) expressed as declarative terrain ops gated by `year >= triggerYear`.

### Layer 4: Combinatorial Art (`CultureStyle × SettlementTier` + Hero Wonders)
You do not need custom art per city:
- **~12 Procedural Architectural Style Kits** in `InkCanvas`:
  - `PrehistoricMegalith`, `MesopotamianMudbrick`, `EgyptianMonumental`, `GrecoRomanClassical`, `CelticNordicTimber`, `EastAsianPagoda`, `SouthAsianTemple`, `IslamicDome`, `MesoamericanPyramid`, `MedievalEuropeanStone`, `EarlyModernColonial`, `IndustrialModern`.
  - Each kit defines 4 tiers (`Camp`, `Hamlet`, `Town`, `Metropolis`, `Ruin`).
- **~50–150 Bespoke Hero Wonders:** Iconic standees (Great Pyramid, Parthenon, Colosseum, Hagia Sophia, Great Wall, Angkor Wat, Machu Picchu) that visually anchor regions and act as compass landmarks.

---

## 3. Map Projection, Scale & East-West World Wrapping

### Why Equirectangular (Plate Carrée) + Cylindrical Wrap Wins for 2.5D Tabletop
- **O(1) Coordinate Conversion:**
  $$x = \frac{\text{lon}}{180^\circ} \cdot \frac{W_{\text{world}}}{2}, \qquad z = -\frac{\text{lat}}{90^\circ} \cdot \frac{H_{\text{world}}}{2}$$
- **Seamless Circumnavigation:**
  - World width $W_{\text{world}}$ wraps modulo $W_{\text{world}}$ along $X$ (crossing the International Date Line at $\pm 180^\circ$ seamlessly streams chunks from the opposite side).
  - High-latitude polar caps ($|\text{lat}| > 78^\circ$) transition into impassable `GlacialIce` pack sheets, avoiding polar projection distortion and singularities.
- **Recommended Global Tabletop Scale:**
  - Full Earth canvas: **`4096m × 2048m`** (~10 km per tabletop meter at the equator).
  - Regional vertical slice (e.g., Mediterranean Basin): **`1024m × 512m`** (~4 km per tabletop meter) for denser city spacing and naval island-hopping.

---

## 4. Primary Focus: Biblical & Ancient World Timeline (`~3000 BCE` Onward, with Worldwide Context)

Increation's primary content focus is traversing the **timeline of the Bible** (`~3000 BCE` through the 1st century CE and beyond) while accounting for **contemporaneous worldwide events** on the same unified `HistoricalYear` axis.

- **Detailed Design & Handoff Plan:** See [`BIBLICAL_TIMELINE_PLAN.md`](file:///c:/git/increation/BIBLICAL_TIMELINE_PLAN.md) for the full era breakdown, Ancient Near East + Mediterranean geographic bounds (`20°N–48°N, -10°W–56°E`), worldwide anchor events, non-linear timeline zoom notes, and `Ctrl+K` Command Palette roadmap.
- **Current Working Vertical Slice (`Mediterranean Antiquity`):**
  - **Geographic Bounds:** `lat ∈ [28°N, 48°N]`, `lon ∈ [-10°W, 38°E]` (backed by Natural Earth 1:50m `.dem16`, `.clim`, and 61 `.rivers`).
  - **Starter Chronicle:** [`data/mediterranean_chronicle.json`](file:///c:/git/increation/data/mediterranean_chronicle.json) — 10 keyframed cities (including Rome, Carthage, Athens, Alexandria, Constantinople, Jerusalem, Pompeii, Syracuse, Massalia, Memphis & Giza), 7 bespoke hand-inked Hero Wonders, 5 empire polygons with watercolor frontier washes & dashed ink borders, A\* land/sea trade routes, and the 79 CE Vesuvius mutation.
  - **Eatscript Entry Point:** [`scenes/mediterranean_antiquity.eats`](file:///c:/git/increation/scenes/mediterranean_antiquity.eats).

---

## 5. Implementation Roadmap

1. **Phase 1 (Complete):** Core C++20 types (`MapProjection`, `EarthAtlas`, `HistoryChronicle`), JSON chronicle loader, and CMake project structure.
2. **Phase 2 (Complete):** Compact binary loaders (`.dem16`, `.clim`, `.rivers`), Python GIS baker (`tools/bake_earth_data.py`) for ETOPO1 & Natural Earth 1:50m, and world-space AABB culling.
3. **Phase 3 (Complete):** Eatscharted WebGPU bridge (`ChartWorld` external terrain sampler & custom overlays), 7 bespoke Hero Wonder `InkCanvas` standees, cached A\* land/sea routing, empire watercolor frontier bands & dashed borders, interactive draggable timeline, and `Ctrl+K` Command Palette.
4. **Phase 4 (Next — Biblical & Worldwide Timeline):** Expand bounds to the Ancient Near East + Mediterranean (`20°N–48°N, -10°W–56°E`) and timeline floor to `3000 BCE`, author the Biblical + worldwide chronicle (`scriptureRef`, journeys, events, Ancient Near East Wonders), add multi-scale timeline zoom, and add click-to-inspect Chronicle Cards.
