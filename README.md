# Increation (`c:\git\increation`)

**Increation** is a 2.5D "Living Cartography" exploration engine for traversing **the real world throughout human history**, built on the architectural foundation of [Eatscharted](file:///c:/git/eatscharted/README.md).

Instead of storing massive GIS databases or separate maps for every era, Increation combines:
- A **compact 4-layer Earth skeleton** (low-res global DEM/bathymetry, coarse climate grid, major river polylines, and deterministic procedural micro-detail).
- An **event-sourced `HistoryChronicle`** (keyframed POIs, temporal trade-route edges, coarse empire territories, and era-gated terrain mutations) evaluated live at any `HistoricalYear`.

## Directory Layout

```text
c:\git\increation\
├── BLUEPRINT.md                        # Full architecture & minimal Earth-history data schema
├── AGENTS.md                           # Build & GPU process safety rules
├── CMakeLists.txt                      # C++20 increation_core library build
├── include/increation/
│   ├── geo_types.hpp                   # LatLon, MapProjection, HistoricalYear, CultureStyle, WonderId
│   ├── earth_atlas.hpp                 # EarthDemGrid, ClimateEpochModel, MajorRiverNetwork, EarthAtlas
│   └── history_chronicle.hpp           # Keyframed HistoricalPoi, TradeRouteEdge, EmpireTerritory, Chronicle
├── src/
│   ├── geo_projection.cpp              # Equirectangular tabletop projection & east-west wrapping
│   ├── earth_atlas.cpp                 # DEM + fractal coastline/elevation sampler
│   └── history_chronicle.cpp           # Live evaluateAtYear() resolver
├── data/
│   └── mediterranean_chronicle.json    # Vertical slice dataset (500 BCE – 500 CE)
└── scenes/
    └── mediterranean_antiquity.eats    # Sample Eatscript scene recipe
```

## Documentation

- **[Architectural Blueprint (`BLUEPRINT.md`)](file:///c:/git/increation/BLUEPRINT.md):** Data budget, 4-layer Earth stack, event-sourced history schema, projection & wrapping math, and phased roadmap.
- **[Agent & Build Safety Rules (`AGENTS.md`)](file:///c:/git/increation/AGENTS.md):** Strict policies regarding manual testing and Windows GPU process safety.
