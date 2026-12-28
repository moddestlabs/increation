# Increation — Biblical & Worldwide Ancient History Plan (`~3000 BCE` Onward)

> **Handoff & Design Document** for continuing Increation in a new session.
> Captures the current implemented baseline, the Biblical + Worldwide timeline focus (`~3000 BCE` onward), recommended geographic bounds, schema extensions, and concrete next steps.

---

## 1. Core Direction & Timeline Focus

- **Primary Focus:** Traverse and visualize the **timeline of the Bible**—from the early post-Flood / patriarchal ancient world (`~3000 BCE`) through the Old Testament kingdoms, exiles, and intertestamental period into the New Testament era (`1st century CE` and beyond)—while **accounting for contemporaneous worldwide events** on the same unified `HistoricalYear` axis.
- **Starting Time Floor:** **`3000 BCE` (`-3000`)** for now (no need for Ice Age / 20,000 BCE paleo-shorelines yet; focus detail on `3000 BCE – 100 CE+`).
- **People / Entities Policy:** All fantasy enemies, combat, and generic NPCs are removed. Keep the player explorer/ship standee for navigation; historical people/figures and narrative encounters will be designed purposefully later.

---

## 2. Current Implemented Baseline (Ready & Verified)

Everything below is built and compiles cleanly into `C:\git\increation\build\Release\increation.exe` (via `cmake --build build --config Release --target increation --parallel`):

- **Engine Bridge:** Linked against sibling repo `c:\git\eatscharted` (`eatscharted_render` / `eatscharted_core` / `eats_script`) using additive hooks (`ChartWorld::setExternalTerrainSampler`, `setCustomHudCallback`, `setCustomChunkOverlayCallback`, `setEntitiesEnabled`, `setInputCaptured`, `inkAtlasMut`).
- **Real-World GIS Data Pipeline:**
  - Compact binary loaders in `EarthAtlas`: `INCRDEM1` (`.dem16`), `INCRCLM1` (`.clim`), `INCRRVR1` (`.rivers`).
  - Zero-dependency Python baker [`tools/bake_earth_data.py`](file:///c:/git/increation/tools/bake_earth_data.py) supporting ETOPO1/GEBCO GeoTIFFs and Natural Earth 1:50m land & river GeoJSON (`--fetch-natural-earth`) + mountain chain relief.
  - Precomputed world-space river & trade-route AABB culling for fast chunk baking.
- **Event-Sourced History (`HistoryChronicle`):**
  - Zero-dependency JSON loader (`loadFromJsonFile`) parsing keyframed POIs, temporal trade/journey routes, empire polygons, and era-gated terrain mutations.
  - Cached slope- & bathymetry-weighted A\* pathing for land highways and maritime lanes.
  - Ground-draped antique atlas **empire watercolor frontier bands + dashed colored ink borders** (`ChartFlags::IsTerritoryBorder` / `IsTerritoryWash`).
  - 7 bespoke 64×64 hand-inked **Hero Wonder** standees ([`src/wonder_ink.cpp`](file:///c:/git/increation/src/wonder_ink.cpp)): Colosseum, Parthenon, Pharos Lighthouse, Hagia Sophia, Great Pyramids, Cothon of Carthage, Second Temple.
- **Navigation & UX:**
  - **Interactive draggable bottom timeline bar** with diff-gated rebuilds (smooth scrubbing).
  - **`Ctrl+K` / `Ctrl+P` Command Palette** ([`src/command_palette.cpp`](file:///c:/git/increation/src/command_palette.cpp)) with fuzzy search across cities, era bookmarks, direct year jumps (`218 bce`, `79`, `537 ce`), and view commands.
  - **`1`–`9` / `Tab`** city fast-travel and **`-` / `+`** (`[` / `]`, `,` / `.`) keyboard time stepping.

---

## 3. Geographic Expansion: Ancient Near East + Mediterranean (Then Full Globe)

The current Mediterranean slice (`28°N–48°N, -10°W–38°E`) cuts off **Mesopotamia (Ur, Babylon, Nineveh, Susa)**, **Sinai / Red Sea**, and **Upper Egypt (Thebes)**.

### Recommended Immediate Map Slice (`ancient_near_east_mediterranean`)
- **Bounds:** `lat ∈ [20°N, 48°N]`, `lon ∈ [-10°W, 56°E]` (Iberia/Rome to Susa/Persian Gulf; Black Sea/Alps to Upper Egypt/Arabia).
- **Tabletop Size:** `1408m × 640m` (or `1536m × 768m`) with `1536×768` `.dem16` baked from Natural Earth 1:50m + Tigris, Euphrates, Nile, Jordan, and Mediterranean mountain chains (Zagros, Taurus, Mount Ararat, Mount Lebanon, Sinai, Alps, Apennines).
- **Future Full-Globe Step:** `--preset global` (`4096×2048` DEM, `wrapLongitude = true`) to bring in contemporaneous **Indus Valley, China (Shang/Zhou/Qin/Han), Mesoamerica (Olmec/Maya), and Northern Europe (Stonehenge)** on the exact same timeline.

---

## 4. Proposed Biblical & Worldwide Timeline Architecture (`3000 BCE – 100 CE+`)

### Key Biblical Eras & Anchor Locales
| Era | Approx. Years | Key Locales | Key Journeys / Events / Wonders |
|---|---|---|---|
| **Early Ancient World** | `3000 – 2100 BCE` | Ur, Uruk, Babel/Babylon, Memphis & Giza | Ziggurat of Ur, Great Pyramids (`~2560 BCE`), Early Dynastic Egypt & Sumer |
| **Patriarchal Era** | `2100 – 1800 BCE` | Ur → Haran → Shechem, Bethel, Hebron, Beersheba, Egypt | *Abraham's Journey* route, Canaanite city-states |
| **Sojourn & Exodus** | `1800 – 1400 BCE` | Goshen/Avaris, Pi-Ramesses, Mount Sinai, Kadesh-Barnea, Jericho | *Exodus Route* across Sinai, Nile Delta |
| **Judges & Conquest** | `1400 – 1050 BCE` | Jericho, Shiloh, Hebron, Ashkelon/Gaza (Philistia), Tyre | Tabernacle at Shiloh, Philistine coastal pentapolis |
| **United Monarchy** | `1050 – 930 BCE` | Jerusalem, Bethlehem, Samaria/Shechem, Tyre, Damascus | **First Temple (Solomon's Temple)** (`~960 BCE`), Phoenician maritime trade |
| **Divided Kingdom** | `930 – 586 BCE` | Jerusalem (Judah), Samaria (Israel), Nineveh, Babylon, Damascus | Assyrian Empire (`722 BCE` fall of Samaria), Neo-Babylonian Empire (`586 BCE` fall of Jerusalem, **Ishtar Gate / Hanging Gardens**) |
| **Exile & Persian Return** | `586 – 332 BCE` | Babylon, Susa, Ecbatana, Jerusalem | Cyrus's Decree (`539 BCE`), **Second Temple** (`516 BCE`), Persian Royal Road |
| **Hellenistic & Intertestamental** | `332 – 63 BCE` | Alexandria, Antioch, Jerusalem, Athens, Rome, Carthage | Alexander's conquests, **Pharos Lighthouse**, Septuagint in Alexandria, Maccabean / Hasmonean Judah |
| **1st Century CE (Gospels & Acts)** | `4 BCE – 100 CE` | Bethlehem, Nazareth, Capernaum, Jerusalem, Caesarea, Antioch, Tarsus, Ephesus, Corinth, Athens, Rome | **Herod's Temple**, **Paul's Missionary Journeys** (land + maritime routes), Siege of Jerusalem (`70 CE`), Vesuvius (`79 CE`), **Colosseum** (`80 CE`), Patmos (`~95 CE`) |

### Contemporaneous Worldwide Anchors (for Global Mode / Timeline Context)
- `~2600–1900 BCE`: Indus Valley Civilization (Harappa, Mohenjo-daro)
- `~2500 BCE`: Stonehenge (Britain)
- `~1600–1046 BCE`: Shang Dynasty (Anyang, China)
- `~1200–400 BCE`: Olmec Civilization (San Lorenzo / La Venta, Mesoamerica)
- `~500 BCE`: Classical Greece, Achaemenid Persia, Spring & Autumn China (Confucius)
- `~260 BCE`: Maurya Empire (Ashoka, India)
- `~220 BCE – 220 CE`: Qin & Han Dynasties (**Great Wall**, Silk Road linking East Asia to the Mediterranean)

---

## 5. Helpful Technical Notes for the Next Session

1. **Non-Linear or Multi-Scale Timeline Bar:**
   - Spanning `3000 BCE – 100 CE` (`3,100` years) on a 700px bar gives ~4.4 years per pixel, which makes fine-tuning 1st-century CE events (`30 CE` vs `70 CE` vs `79 CE`) tight.
   - **Recommended solution:** Support **Era Zoom / Focus Ranges** (selectable via `Ctrl+K` or tabs on the timeline bar: *Full 3000 BCE–100 CE*, *Patriarchs & Exodus*, *Kingdoms & Exile*, *1st Century CE*) plus fine stepping (`-`/`+` = ±10y, Shift+`-`/`+` = ±1y, `,`/`.` = ±100y).
2. **Chronicle Schema Extensions (`history_chronicle.hpp` + JSON):**
   - Add optional `scriptureRef` (e.g., `"Genesis 11:31–12:5"`, `"Acts 17:16–34"`) and `historicalNote` fields to `PoiKeyframe`, `TradeRouteEdge` (or a new `JourneyPath` type for Abraham / Exodus / Paul's Journeys), and a `HistoricalEvent` struct (`year`, `title`, `location`, `scriptureRef`, `summary`, `isWorldwide`).
   - Add a **Click-to-Inspect Chronicle Card** (using `ChartWorld::raycast`) so clicking a city or event marker displays its keyframed historical & biblical context for the active year.
3. **Additional Bespoke Hero Wonders (`src/wonder_ink.cpp`):**
   - Add **Ziggurat of Ur**, **Solomon's First Temple**, **Babylon / Ishtar Gate**, **Mount Sinai**, and **Temple of Artemis (Ephesus)** alongside the existing 7 Wonders. Note: if we need more than 32 `InkLayer` slots, Eatscharted's `InkLayer::kCount` can be bumped cleanly (e.g., to `48` or `64`).
4. **Command Palette (`Ctrl+K`) Evolution:**
   - Already supports fuzzy search across `CITY`, `ERA`, `YEAR`, and `VIEW`. Next: add `EVENT` and `JOURNEY` categories (e.g., typing `"exodus"`, `"paul"`, `"genesis"`, `"babylon"`, `"david"`) so `Ctrl+K` jumps both the **camera** and the **timeline year** in a single action!
5. **Build & Policy Reminder (`AGENTS.md`):**
   - Never run automated tests or launch GPU executables from agent shells. Always build with `cmake --build build --config Release --target increation --parallel` (or `.\build.ps1 -NoRun -NoLaunch`) and let the user launch `increation.exe` manually.
