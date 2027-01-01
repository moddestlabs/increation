#ifndef __EMSCRIPTEN__
#include "core/audio_mixer.hpp"
#include "core/video_exporter.hpp"
#endif
#include "chronicle_script_api.hpp"
#include "core/map_controller.hpp"
#include "core/timeline.hpp"
#include "core/wgpu_context.hpp"
#include "increation/chronicle_bridge.hpp"
#include "increation/earth_atlas.hpp"
#include "render/cross_section_pass.hpp"
#include "render/globe_pass.hpp"
#include "render/overlay_pass.hpp"
#include "render/postfx_pass.hpp"
#include "render/ribbon_pass.hpp"
#include "render/terrain_pass.hpp"
#include "render/tile_terrain_pass.hpp"
#include "script/script_engine.hpp"
#include "text/text_engine.hpp"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#include <emscripten/html5.h>
#elif defined(_WIN32)
#include <windows.h>
#endif

#include <GLFW/glfw3.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <functional>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

fs::path getExecutableDir(const char* argv0) {
#ifdef _WIN32
    std::wstring buf(MAX_PATH, L'\0');
    DWORD len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    while (len == buf.size() && GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        buf.resize(buf.size() * 2);
        len = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
    }
    if (len > 0) {
        buf.resize(len);
        return fs::path(buf).parent_path();
    }
#endif
    if (argv0 && argv0[0] != '\0') {
        std::error_code ec;
        fs::path p = fs::weakly_canonical(fs::path(argv0), ec);
        if (!ec && p.has_parent_path()) return p.parent_path();
    }
    return fs::current_path();
}

fs::path findRepoRoot(const fs::path& exeDir) {
#ifdef __EMSCRIPTEN__
    (void)exeDir;
    return fs::path("/");
#else
    auto walkUp = [](fs::path dir) -> fs::path {
        std::error_code ec;
        dir = fs::weakly_canonical(dir, ec);
        if (ec) return {};
        while (!dir.empty()) {
            if (fs::exists(dir / "styles" / "map-explainer" / "shaders" / "terrain.wgsl", ec)) {
                return dir;
            }
            fs::path parent = dir.parent_path();
            if (parent == dir) break;
            dir = parent;
        }
        return {};
    };
    if (fs::path p = walkUp(fs::current_path()); !p.empty()) return p;
    if (fs::path p = walkUp(exeDir); !p.empty()) return p;
    return fs::current_path();
#endif
}

void printUsage() {
    std::cout << "Increation v2 — True-Scale Interactive Historical Map & 4K/60fps Video Engine\n"
              << "Usage:\n"
              << "  increation                                  # Interactive Biblical & Ancient World Explorer\n"
              << "  increation --script <story.eats> [--preview | --export-video <dir>]\n"
              << "  increation --timeline <timeline.json> [--preview | --export-video <dir>]\n"
              << "             [--region <dir>] [--inset <dir>] [--chronicle <json>]\n"
              << "             [--width 1920] [--height 1080] [--fps 60] [--msaa 4]\n"
              << "             [--ffmpeg-bin <path>] [--video-encoder auto|nvenc|amf|qsv|x264]\n";
}

struct InteractiveAppState {
    seas::WgpuContext* gpu = nullptr;
    seas::MapController* controller = nullptr;
    increation::ChronicleBridge* bridge = nullptr;
    seas::TerrainPass* baseTerrain = nullptr;
    seas::TileTerrainPass* tileTerrain = nullptr;
    seas::RibbonPass* ribbonPass = nullptr;
    seas::Timeline* liveTimeline = nullptr;
    seas::ScriptEngine* scriptEngine = nullptr;
    std::function<void()> onReloadScript;

    // Interactive Eatscript Story / Guided Tour playback state
    bool storyMode = false;
    bool storyPlaying = false;
    bool storyPausedAtStop = false;
    double storyTimeSec = 0.0;
    size_t nextPauseIdx = 0;
    std::string storyPromptText;

    seas::ChronicleCardHud card{};
    bool paletteOpen = false;
    std::string paletteQuery;
    int paletteSelected = 0;
    std::vector<increation::SearchHit> paletteHits;

    bool draggingTimeline = false;
    bool leftDown = false;
    double leftDownX = 0.0;
    double leftDownY = 0.0;
    double cursorX = 0.0;
    double cursorY = 0.0;

#ifdef __EMSCRIPTEN__
    bool touchActive = false;
    bool touchDraggingTimeline = false;
    bool touchWasMulti = false;
    double touchDownX = 0.0;
    double touchDownY = 0.0;
    double touchLastX = 0.0;
    double touchLastY = 0.0;
    double pinchLastDist = 0.0;
    double pinchLastMidX = 0.0;
    double pinchLastMidY = 0.0;
    double pinchLastAngle = 0.0;
    double pinchAccumRotDeg = 0.0;
    bool pinchRotUnlocked = false;
#endif

    bool showEmpires = true;
    bool showRoutes = true;
    bool showHud = true;
    bool showTiltShift = true;
    bool genesisAutoPlay = false;
    bool routesDirty = true;
    bool yearDirty = true;

    std::string toastText;
    double toastTimer = 0.0;

    void showToast(const std::string& msg, double sec = 2.6) {
        toastText = msg;
        toastTimer = sec;
    }

    void refreshPaletteHits() {
        paletteHits = bridge->search(paletteQuery);
        if (paletteHits.empty()) paletteSelected = 0;
        else paletteSelected = std::clamp(paletteSelected, 0, static_cast<int>(paletteHits.size()) - 1);
    }

    void executePaletteSelection() {
        if (paletteHits.empty()) return;
        const auto& hit = paletteHits[std::clamp(paletteSelected, 0, static_cast<int>(paletteHits.size()) - 1)];

        if (hit.kind == increation::SearchHit::Kind::Era) {
            int idx = std::atoi(hit.id.c_str());
            bridge->setEraZoomIndex(idx, true);
            if (idx == 0) {
                controller->flyTo(12.0, 20.0, 11800000.0, 0.0, 0.0, 1.4);
            }
            genesisAutoPlay = false;
            yearDirty = true;
            routesDirty = true;
            showToast("Era focus: " + hit.title);
        } else {
            genesisAutoPlay = false;
            if (hit.hasOrderKey) {
                if (bridge->setOrderKey(hit.targetOrderKey, false)) {
                    yearDirty = true;
                    routesDirty = true;
                }
            } else if (hit.hasYear) {
                if (bridge->setYear(hit.targetYear, false)) {
                    yearDirty = true;
                    routesDirty = true;
                }
            }
            if (hit.hasLocation) {
                const double pitch = (hit.targetAltM > 3000000.0) ? 0.0 : 52.0;
                controller->flyTo(hit.lat, hit.lon, hit.targetAltM, pitch, 0.0, 1.5);
            }
            if (hit.kind == increation::SearchHit::Kind::City) {
                bridge->buildCardForPoiId(hit.id, card);
            } else if (hit.kind == increation::SearchHit::Kind::Event) {
                for (const auto& ev : bridge->chronicle().events()) {
                    if (ev.id == hit.id) { bridge->buildCardForEvent(ev, card); break; }
                }
            } else if (hit.kind == increation::SearchHit::Kind::Journey) {
                for (const auto& rt : bridge->chronicle().routes()) {
                    if (rt.id == hit.id) { bridge->buildCardForJourney(rt, card); break; }
                }
            }
        }
        paletteOpen = false;
    }
};

} // namespace

int main(int argc, char** argv) {
    const fs::path exeDir = getExecutableDir(argc > 0 ? argv[0] : nullptr);
    const fs::path repoRoot = findRepoRoot(exeDir);

    std::string timelinePath;
    std::string scriptPath;
    std::string regionDir;
    std::string insetDir;
    std::string chroniclePath;
    std::string shaderDir;
    std::string exportVideoDir;
    std::string ffmpegBin;
    std::string videoEncoder = "auto";
    uint32_t width = 1600;
    uint32_t height = 900;
    uint32_t fps = 60;
#ifdef __EMSCRIPTEN__
    uint32_t msaa = 1;
#else
    uint32_t msaa = 4;
#endif
    bool previewScripted = false;
    bool preferLowPower = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "--timeline" || arg == "-t") && i + 1 < argc) {
            timelinePath = argv[++i];
        } else if ((arg == "--script" || arg == "-s") && i + 1 < argc) {
            scriptPath = argv[++i];
        } else if (arg == "--region" && i + 1 < argc) {
            regionDir = argv[++i];
        } else if (arg == "--inset" && i + 1 < argc) {
            insetDir = argv[++i];
        } else if (arg == "--chronicle" && i + 1 < argc) {
            chroniclePath = argv[++i];
        } else if (arg == "--shaders" && i + 1 < argc) {
            shaderDir = argv[++i];
        } else if (arg == "--export-video" && i + 1 < argc) {
            exportVideoDir = argv[++i];
            if (width == 1600 && height == 900) { width = 1920; height = 1080; }
        } else if (arg == "--ffmpeg-bin" && i + 1 < argc) {
            ffmpegBin = argv[++i];
        } else if (arg == "--video-encoder" && i + 1 < argc) {
            videoEncoder = argv[++i];
        } else if (arg == "--width" && i + 1 < argc) {
            width = static_cast<uint32_t>(std::stoul(argv[++i]));
        } else if (arg == "--height" && i + 1 < argc) {
            height = static_cast<uint32_t>(std::stoul(argv[++i]));
        } else if (arg == "--fps" && i + 1 < argc) {
            fps = static_cast<uint32_t>(std::stoul(argv[++i]));
        } else if (arg == "--msaa" && i + 1 < argc) {
            msaa = static_cast<uint32_t>(std::stoul(argv[++i]));
        } else if (arg == "--preview") {
            previewScripted = true;
        } else if (arg == "--low-power") {
            preferLowPower = true;
        } else if (arg == "--help" || arg == "-h") {
            printUsage();
            return 0;
        }
    }

    const bool exportMode = !exportVideoDir.empty();
    const bool scriptedMode = exportMode || previewScripted || !timelinePath.empty();

    seas::Timeline timeline;
    if (!timelinePath.empty()) {
        if (!timeline.loadFromJsonFile(timelinePath)) {
            return 1;
        }
    } else if (scriptedMode && scriptPath.empty()) {
        std::cerr << "[Increation] --export-video / --preview requires --timeline <path> or --script <path.eats>\n";
        return 1;
    } else {
        timeline.slug = "biblical_world_interactive";
        timeline.title = "Increation — Biblical & Ancient World Atlas";
        timeline.sourceLine = "Elevation: AWS Terrain Tiles  |  Imagery: Sentinel-2 Cloudless 2016 (EOX, CC BY 4.0)  |  Relief x3";
        timeline.showYearBadge = true;
    }

    // Resolve default assets relative to repoRoot
    if (shaderDir.empty()) {
        shaderDir = (repoRoot / "styles" / "map-explainer" / "shaders").string();
    }
    const std::string assetDir = (repoRoot / "styles" / "map-explainer" / "assets").string();
    const std::string styleFontDir = (repoRoot / "styles" / "map-explainer" / "fonts").string();

    if (regionDir.empty()) {
        fs::path macro = repoRoot / "data" / "regions" / "ancient_near_east";
        fs::path fallbackInset = repoRoot / "data" / "regions" / "galilee_inset";
        if (fs::exists(macro / "region.json")) regionDir = macro.string();
        else if (fs::exists(fallbackInset / "region.json")) regionDir = fallbackInset.string();
    }
    if (insetDir.empty()) {
        fs::path galilee = repoRoot / "data" / "regions" / "galilee_inset";
        if (fs::exists(galilee / "region.json") && fs::weakly_canonical(galilee) != fs::weakly_canonical(regionDir)) {
            insetDir = galilee.string();
        }
    }
    if (chroniclePath.empty()) {
        if (!timeline.chroniclePath.empty()) {
            fs::path p = timeline.chroniclePath;
            chroniclePath = p.is_absolute() ? p.string() : (repoRoot / p).string();
        } else {
            fs::path defChron = repoRoot / "data" / "biblical_world_chronicle.json";
            if (fs::exists(defChron)) chroniclePath = defChron.string();
        }
    }

    // Load HistoryChronicle
    increation::ChronicleBridge bridge;
    if (!chroniclePath.empty() && fs::exists(chroniclePath)) {
        std::string err;
        if (bridge.loadChronicle(chroniclePath, &err)) {
            bridge.setYear(scriptedMode ? timeline.defaultYear : -960, true);
            std::cout << "[Increation] Chronicle loaded: " << chroniclePath
                      << " (" << bridge.chronicle().poiCount() << " POIs, "
                      << bridge.chronicle().eventCount() << " events, "
                      << bridge.chronicle().routeCount() << " routes)\n";
        } else {
            std::cerr << "[Increation] Chronicle load warning: " << err << "\n";
        }
    }

    // Optional Eatscript Story / Customization Engine
    seas::ScriptEngine scriptEngine;
    if (!scriptPath.empty()) {
        seas::ScriptHostContext sctx{};
        sctx.timeline = &timeline;
        sctx.repoRoot = repoRoot.string();
        increation::attachChronicleScriptApi(sctx, &bridge);
        scriptEngine.bind(sctx);
        std::string serr;
        if (!scriptEngine.runFile(scriptPath, &serr)) {
            std::cerr << "[Increation] Failed to run Eatscript '" << scriptPath << "': " << serr << "\n";
            return 1;
        }
        std::cout << "[Increation] Eatscript loaded: " << scriptEngine.loadedPath()
                  << " (duration=" << timeline.totalDurationSec << "s, routes=" << timeline.routes.size()
                  << ", labels=" << timeline.labels.size() << ", cards=" << timeline.cards.size()
                  << ", pauses=" << timeline.pausePoints.size() << ")\n";
        if (bridge.isLoaded() && !timeline.yearTrack.empty()) {
            bridge.setYear(timeline.defaultYear, true);
        }
    }

    // Initialize WebGPU Context
    seas::WgpuContext gpu;
    seas::WgpuContextConfig cfg;
    cfg.width = width;
    cfg.height = height;
    cfg.msaaSamples = msaa;
    cfg.headless = exportMode;
    cfg.preferLowPowerGpu = preferLowPower;
    cfg.windowTitle = scriptedMode ? ("Increation Preview — " + timeline.title)
                                   : "Increation — Interactive Biblical & Ancient World Atlas";

    if (!gpu.initialize(cfg)) {
        std::cerr << "[Increation] WebGPU initialization failed.\n";
        return 1;
    }

    // Initialize Render Passes
    seas::PostFxPass postFx;
    if (!postFx.initialize(gpu, shaderDir)) return 1;
    const WGPUTextureFormat hdrFmt = postFx.hdrFormat();

    seas::GlobePass globePass;
    const std::string globalDemPath = (repoRoot / "data" / "earth_global.dem16").string();
    seas::PlanetElevationRaster globeDem{};
    {
        increation::EarthDemGrid demGrid{};
        std::string demErr;
        if (!globalDemPath.empty() && demGrid.loadFromFile(globalDemPath, &demErr)) {
            globeDem.width = demGrid.width;
            globeDem.height = demGrid.height;
            globeDem.elevationMeters = std::move(demGrid.elevationMeters);
        }
    }
    seas::PlanetConfig earthPlanet{};
    earthPlanet.verticalExaggeration = 3.0f;
    earthPlanet.sunElevationDeg = 22.0f;
    earthPlanet.sunAzimuthDeg = 245.0f;
    globePass.initialize(gpu, shaderDir, assetDir, hdrFmt,
                         globeDem.valid() ? &globeDem : nullptr,
                         earthPlanet);

    // Primary terrain: worldwide streaming slippy-tile quadtree (zero edges, zoom-anywhere z2..z11)
    // Falls back to legacy static regional bake only when --region is explicitly specified.
    const bool useStaticRegion = !regionDir.empty() && fs::exists(fs::path(regionDir) / "region.json") && !insetDir.empty() && false;
    (void)useStaticRegion;

    seas::TileTerrainPass tileTerrain;
    const std::string tileCacheDir = (repoRoot / "data" / "tile_cache").string();
    const std::string globalClimatePath = (repoRoot / "data" / "earth_global.clim").string();
    seas::PlanetClimateRaster earthClimate{};
    {
        increation::EarthClimateGrid climGrid{};
        std::string climErr;
        if (!globalClimatePath.empty() && climGrid.loadFromFile(globalClimatePath, &climErr)) {
            earthClimate.width = climGrid.width;
            earthClimate.height = climGrid.height;
            earthClimate.temperature = std::move(climGrid.temperature);
            earthClimate.moisture = std::move(climGrid.moisture);
        }
    }
    tileTerrain.initialize(gpu, tileCacheDir, shaderDir, hdrFmt,
                           earthClimate.valid() ? &earthClimate : nullptr,
                           earthPlanet);

    seas::TerrainPass baseTerrain;
    seas::TerrainPass insetTerrain;
    std::array<float, 4> insetCutoutKm = {1.0f, 1.0f, -1.0f, -1.0f};
    if (!tileTerrain.isReady() && !regionDir.empty() && fs::exists(fs::path(regionDir) / "region.json")) {
        baseTerrain.initialize(gpu, regionDir, shaderDir, hdrFmt, 3.0f, 20.0f, 245.0f);
        if (baseTerrain.isReady() && !insetDir.empty() && fs::exists(fs::path(insetDir) / "region.json")) {
            if (insetTerrain.initialize(gpu, insetDir, shaderDir, hdrFmt, 3.0f, 20.0f, 245.0f)) {
                insetCutoutKm = insetTerrain.footprintInBaseKm(baseTerrain, 1.5f);
            }
        }
    }

    seas::RibbonPass ribbonPass;
    if (tileTerrain.isReady()) {
        ribbonPass.initializeStreaming(gpu, shaderDir, hdrFmt);
    } else if (baseTerrain.isReady()) {
        ribbonPass.initialize(gpu, baseTerrain, timeline.routes, shaderDir, hdrFmt);
    }

    seas::CrossSectionPass crossPass;
    if (baseTerrain.isReady() && timeline.crossSection.enabled) {
        crossPass.initialize(gpu, baseTerrain, timeline.crossSection, shaderDir, hdrFmt);
    }

    seas::TextEngine textEngine;
    textEngine.initialize(2048);

    seas::OverlayPass overlayPass;
    overlayPass.initialize(gpu, textEngine, shaderDir, styleFontDir);

    // Preserve static timeline labels/routes for scripted & Eatscript story merging
    std::vector<seas::MapLabel> staticTimelineLabels = timeline.labels;
    std::vector<seas::MapRoute> staticTimelineRoutes = timeline.routes;

    // Helper to sync Chronicle routes, labels & Genesis/Tectonic state into GPU passes
    int32_t lastSyncedYear = std::numeric_limits<int32_t>::min();
    std::vector<seas::MapRoute> activeStreamingRoutes;
    auto syncChronicleToGpu = [&](double orderKey, bool showEmpires, bool showRoutes, bool mergeWithTimeline) {
        std::vector<seas::MapRoute> chronRoutes;
        std::vector<seas::MapLabel> chronLabels;
        if (bridge.isLoaded()) {
            bridge.setOrderKey(orderKey, false);
            bridge.buildRenderData(chronRoutes, chronLabels, showEmpires, showRoutes, -10.0);
        }

        const increation::ChronoPoint cp = bridge.isLoaded()
            ? bridge.chronoPoint()
            : increation::ChronoTimeline::evaluate(orderKey);

        seas::WorldEnvironmentParams worldEnv{};
        worldEnv.seaLevelOffsetM = cp.renderState.seaLevelOffsetM;
        worldEnv.moistureBias = cp.renderState.moistureBias;
        worldEnv.floraFactor = cp.renderState.floraFactor;
        worldEnv.tempBias = cp.renderState.tempBias;
        worldEnv.lightFactor = cp.renderState.lightFactor;
        worldEnv.skyClear = cp.renderState.skyClear;
        worldEnv.landEmergence = cp.renderState.landEmergence;
        worldEnv.celestialFactor = cp.renderState.celestialFactor;
        worldEnv.tectonicProgress = cp.renderState.tectonicProgress;

        if (globePass.isReady()) {
            globePass.setEnvironment(worldEnv);
        }

        if (mergeWithTimeline) {
            for (const auto& r : staticTimelineRoutes) chronRoutes.push_back(r);
            for (const auto& l : staticTimelineLabels) chronLabels.push_back(l);
        }
        if (tileTerrain.isReady()) {
            tileTerrain.setEnvironment(worldEnv);
            activeStreamingRoutes = std::move(chronRoutes);
        } else if (ribbonPass.isReady() && baseTerrain.isReady()) {
            ribbonPass.setRoutes(gpu, baseTerrain, chronRoutes);
        }
        timeline.routes = staticTimelineRoutes;
        timeline.labels = std::move(chronLabels);
        lastSyncedYear = cp.calendarYear.value_or(increation::ChronoTimeline::kCalendarFloorYear);
    };

    bool tiltShiftEnabled = true;

    auto renderFullFrame = [&](const seas::CameraState& cam,
                               double timeSec,
                               const seas::InteractiveHudState* hud) -> bool {
        WGPUTextureView msaaView = nullptr;
        WGPUTextureView colorTarget = gpu.beginFrame(&msaaView);
        if (!colorTarget) return false;
        if (!postFx.ensureTargets(gpu)) return false;

        WGPUCommandEncoderDescriptor ced{};
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(gpu.device(), &ced);

        const WGPUTextureView hdrColor = postFx.hdrResolveView();
        const WGPUTextureView hdrMsaa = postFx.hdrMsaaView();

        // Smooth continuous globe <-> streaming terrain dissolve
        if (cam.globeBlend < 0.995) {
            if (tileTerrain.isReady()) {
                tileTerrain.render(gpu, encoder, hdrColor, hdrMsaa, cam, timeSec);
                if (ribbonPass.isReady() && !activeStreamingRoutes.empty()) {
                    ribbonPass.renderStreaming(gpu, tileTerrain, activeStreamingRoutes, encoder, hdrColor, hdrMsaa, cam, timeSec);
                }
            } else if (baseTerrain.isReady()) {
                std::array<float, 4> clipPlane = {0.0f, 0.0f, 0.0f, 0.0f};
                if (crossPass.isReady()) {
                    clipPlane = crossPass.computeClipPlane(baseTerrain, timeSec);
                }
                baseTerrain.render(gpu, encoder, hdrColor, hdrMsaa, cam, timeSec, clipPlane, insetCutoutKm);
                if (insetTerrain.isReady()) {
                    insetTerrain.renderAsInset(gpu, encoder, hdrColor, hdrMsaa, baseTerrain.depthView(),
                                               baseTerrain, cam, timeSec, clipPlane);
                }
                if (crossPass.isReady() && clipPlane[3] > 0.01f) {
                    crossPass.render(gpu, baseTerrain, encoder, hdrColor, hdrMsaa, cam, timeSec);
                }
                if (ribbonPass.isReady()) {
                    ribbonPass.render(gpu, baseTerrain, encoder, hdrColor, hdrMsaa, cam, timeSec);
                }
            }
        }

        if (cam.globeBlend > 0.005 && globePass.isReady()) {
            globePass.render(gpu, encoder, hdrColor, hdrMsaa, cam, cam.lat, cam.lon, timeSec);
        }

        // 5. HDR PostFX (bloom on glowing ribbons/beacons + tilt-shift focus + warm documentary grade)
        const float tiltStrength = tiltShiftEnabled
            ? std::clamp((static_cast<float>(cam.pitchDeg) - 10.0f) / 30.0f, 0.35f, 1.0f)
            : 0.0f;
        postFx.render(gpu, encoder, colorTarget, msaaView, timeSec, 0.62f,
                      tiltStrength, static_cast<float>(cam.globeBlend));

        // 6. 2D HarfBuzz Typography, Pins, Year Badge & Interactive HUD
        if (overlayPass.isReady()) {
            overlayPass.render(gpu, textEngine,
                               baseTerrain.isReady() ? &baseTerrain : nullptr,
                               tileTerrain.isReady() ? &tileTerrain : nullptr,
                               timeline, encoder, colorTarget, msaaView, cam, timeSec, hud);
        }

        WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuCommandEncoderRelease(encoder);
        gpu.endFrame(cmd);
        return true;
    };

    // =========================================================================
    // MODE 1: Headless Deterministic 4K/60fps Video Export
    // =========================================================================
#ifndef __EMSCRIPTEN__
    if (exportMode) {
        seas::OfflineAudioMixer mixer(48000);
        std::vector<seas::ScheduledAudioClip> clips;
        for (const auto& beat : timeline.beats) {
            if (!beat.audioPath.empty()) {
                clips.push_back({beat.audioPath, beat.startSec, 1.0f});
            }
        }
        if (!mixer.prepare(clips, timeline.totalDurationSec)) {
            std::cerr << "[Increation] Audio mixer setup failed.\n";
            return 1;
        }

        seas::VideoExportConfig vcfg;
        vcfg.outputDir = exportVideoDir;
        vcfg.ffmpegBin = ffmpegBin;
        vcfg.videoEncoder = videoEncoder;
        vcfg.width = width;
        vcfg.height = height;
        vcfg.fps = fps;
        vcfg.sampleRate = 48000;
        vcfg.durationSec = timeline.totalDurationSec;

        seas::VideoExporter exporter;
        const bool ok = exporter.run(
            gpu, vcfg,
            [&](uint64_t, double timeSec, float) -> bool {
                const auto cam = timeline.evaluateCamera(timeSec);
                const int32_t year = timeline.evaluateHistoricalYear(timeSec);
                if (bridge.isLoaded() && year != lastSyncedYear) {
                    timeline.labels = staticTimelineLabels;
                    timeline.routes = staticTimelineRoutes;
                    syncChronicleToGpu(increation::ChronoTimeline::orderKeyFromYear(year), true, true, true);
                }
                return renderFullFrame(cam, timeSec, nullptr);
            },
            [&](uint64_t frameIndex, int16_t* pcm, uint32_t sampleFrames) {
                mixer.renderFrame(frameIndex, sampleFrames, pcm);
            });

        overlayPass.shutdown();
        postFx.shutdown();
        crossPass.shutdown();
        ribbonPass.shutdown();
        insetTerrain.shutdown();
        baseTerrain.shutdown();
        tileTerrain.shutdown();
        globePass.shutdown();
        gpu.shutdown();
        return ok ? 0 : 1;
    }
#endif

    // =========================================================================
    // MODE 2: Scripted Timeline Interactive Preview
    // =========================================================================
    if (scriptedMode) {
        const auto t0 = std::chrono::steady_clock::now();
        while (!gpu.shouldClose()) {
            gpu.pollEvents();
            const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
            const double timeSec = std::fmod(elapsed, std::max(0.5, timeline.totalDurationSec));
            const auto cam = timeline.evaluateCamera(timeSec);
            const int32_t year = timeline.evaluateHistoricalYear(timeSec);
            if (bridge.isLoaded() && year != lastSyncedYear) {
                timeline.labels = staticTimelineLabels;
                timeline.routes = staticTimelineRoutes;
                syncChronicleToGpu(year, true, true, true);
            }
            renderFullFrame(cam, timeSec, nullptr);
        }
        overlayPass.shutdown();
        postFx.shutdown();
        crossPass.shutdown();
        ribbonPass.shutdown();
        insetTerrain.shutdown();
        baseTerrain.shutdown();
        tileTerrain.shutdown();
        globePass.shutdown();
        gpu.shutdown();
        return 0;
    }

    // =========================================================================
    // MODE 3: Interactive True-Scale Historical Map Explorer
    // =========================================================================
    seas::MapController controller;
    InteractiveAppState app{};
    app.gpu = &gpu;
    app.controller = &controller;
    app.bridge = &bridge;
    app.baseTerrain = &baseTerrain;
    app.tileTerrain = &tileTerrain;
    app.ribbonPass = &ribbonPass;
    app.liveTimeline = &timeline;
    app.scriptEngine = &scriptEngine;

    // Bind live interactive callbacks to Eatscript host (and support F5 hot-reload)
    auto bindLiveScriptHost = [&]() {
        seas::ScriptHostContext sctx{};
        sctx.controller = &controller;
        sctx.timeline = &timeline;
        sctx.liveCard = &app.card;
        sctx.repoRoot = repoRoot.string();
        sctx.onToast = [&](const std::string& msg, double sec) { app.showToast(msg, sec); };
        sctx.onSetVisibility = [&](bool emp, bool rts) {
            app.showEmpires = emp;
            app.showRoutes = rts;
            app.routesDirty = true;
        };
        increation::attachChronicleScriptApi(sctx, &bridge, [&]() {
            app.yearDirty = true;
            app.routesDirty = true;
        });
        scriptEngine.bind(sctx);
    };
    bindLiveScriptHost();

    if (scriptEngine.isLoaded() && scriptEngine.hasStoryTimeline()) {
        app.storyMode = true;
        app.storyPlaying = true;
        app.storyPausedAtStop = false;
        app.storyTimeSec = 0.0;
        app.nextPauseIdx = 0;
        app.storyPromptText.clear();
        if (!timeline.cameraTrack.empty()) {
            controller.setImmediate(timeline.evaluateCamera(0.0));
        }
        app.showToast("Story: " + timeline.title + "  (Space: Pause/Next, F5: Reload)", 4.0);
    }

    app.onReloadScript = [&]() {
        if (!scriptEngine.isLoaded()) {
            app.showToast("No Eatscript loaded (launch with --script <file.eats>)", 3.0);
            return;
        }
        bindLiveScriptHost();
        std::string err;
        if (!scriptEngine.reload(&err)) {
            app.showToast("Eatscript error: " + err, 5.0);
            return;
        }
        staticTimelineLabels = timeline.labels;
        staticTimelineRoutes = timeline.routes;
        app.storyMode = scriptEngine.hasStoryTimeline();
        app.storyPlaying = app.storyMode;
        app.storyPausedAtStop = false;
        app.storyTimeSec = 0.0;
        app.nextPauseIdx = 0;
        app.storyPromptText.clear();
        if (app.storyMode && !timeline.cameraTrack.empty()) {
            controller.setImmediate(timeline.evaluateCamera(0.0));
        }
        if (bridge.isLoaded() && !timeline.yearTrack.empty()) {
            bridge.setYear(timeline.defaultYear, true);
        }
        app.yearDirty = true;
        app.routesDirty = true;
        app.showToast("Reloaded Eatscript: " + fs::path(scriptEngine.loadedPath()).filename().string(), 2.8);
    };

    GLFWwindow* win = gpu.window();
    glfwSetWindowUserPointer(win, &app);

    glfwSetMouseButtonCallback(win, [](GLFWwindow* w, int button, int action, int mods) {
        auto* s = static_cast<InteractiveAppState*>(glfwGetWindowUserPointer(w));
        if (!s || s->paletteOpen) return;
#ifdef __EMSCRIPTEN__
        if (s->touchActive) return;
#endif

        double mx = 0.0, my = 0.0;
        glfwGetCursorPos(w, &mx, &my);
        const float vpW = static_cast<float>(s->gpu->width());
        const float vpH = static_cast<float>(s->gpu->height());

        if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_PRESS) {
            if (s->showHud && increation::ChronicleBridge::isPointInTimelineBar(static_cast<float>(mx), static_cast<float>(my), vpW, vpH)) {
                const int tab = increation::ChronicleBridge::hitTestEraTab(static_cast<float>(mx), static_cast<float>(my), vpW, vpH);
                s->genesisAutoPlay = false;
                if (tab >= 0) {
                    s->bridge->setEraZoomIndex(tab, true);
                    if (tab == 0 && s->controller->camera().altitudeM < 5000000.0) {
                        s->controller->flyTo(12.0, 20.0, 11800000.0, 0.0, 0.0, 1.3);
                    }
                    s->yearDirty = true;
                    s->routesDirty = true;
                } else {
                    s->draggingTimeline = true;
                    if (s->bridge->setOrderKey(s->bridge->orderKeyFromTimelineX(static_cast<float>(mx), vpW, vpH))) {
                        s->yearDirty = true;
                        s->routesDirty = true;
                    }
                }
                return;
            }
            s->leftDown = true;
            s->leftDownX = mx;
            s->leftDownY = my;
        } else if (button == GLFW_MOUSE_BUTTON_LEFT && action == GLFW_RELEASE) {
            if (s->draggingTimeline) {
                s->draggingTimeline = false;
                return;
            }
            if (s->leftDown) {
                s->leftDown = false;
                const double moved = std::hypot(mx - s->leftDownX, my - s->leftDownY);
                if (moved < 5.0) {
                    seas::ChronicleCardHud hitCard{};
                    if (s->bridge->hitTestPoi(static_cast<float>(mx), static_cast<float>(my),
                                              s->gpu->width(), s->gpu->height(),
                                              s->baseTerrain->isReady() ? s->baseTerrain : nullptr,
                                              s->tileTerrain->isReady() ? s->tileTerrain : nullptr,
                                              s->controller->camera(), hitCard)) {
                        s->card = hitCard;
                    }
                }
            }
        }

        s->controller->onMouseButton(button, action, mods, mx, my);
    });

    glfwSetCursorPosCallback(win, [](GLFWwindow* w, double x, double y) {
        auto* s = static_cast<InteractiveAppState*>(glfwGetWindowUserPointer(w));
        if (!s) return;
#ifdef __EMSCRIPTEN__
        if (s->touchActive) return;
#endif
        s->cursorX = x;
        s->cursorY = y;
        if (s->paletteOpen) return;

        if (s->draggingTimeline) {
            s->genesisAutoPlay = false;
            if (s->bridge->setOrderKey(s->bridge->orderKeyFromTimelineX(static_cast<float>(x),
                                                                        static_cast<float>(s->gpu->width()),
                                                                        static_cast<float>(s->gpu->height())))) {
                s->yearDirty = true;
                s->routesDirty = true;
            }
            return;
        }
        s->controller->onCursorPos(x, y, s->gpu->width(), s->gpu->height());
    });

    glfwSetScrollCallback(win, [](GLFWwindow* w, double, double yoffset) {
        auto* s = static_cast<InteractiveAppState*>(glfwGetWindowUserPointer(w));
        if (!s || s->paletteOpen) return;
        s->controller->onScroll(yoffset);
    });

#ifdef __EMSCRIPTEN__
    auto handleTouchEvent = [](int eventType, const EmscriptenTouchEvent* e, void* userData) -> EM_BOOL {
        auto* s = static_cast<InteractiveAppState*>(userData);
        if (!s || !e || s->paletteOpen) return EM_FALSE;

        double cssW = 0.0, cssH = 0.0;
        double scaleX = 1.0, scaleY = 1.0;
        if (emscripten_get_element_css_size("#canvas", &cssW, &cssH) == EMSCRIPTEN_RESULT_SUCCESS &&
            cssW > 1.0 && cssH > 1.0) {
            scaleX = static_cast<double>(s->gpu->width()) / cssW;
            scaleY = static_cast<double>(s->gpu->height()) / cssH;
        }
        const uint32_t vpW = s->gpu->width();
        const uint32_t vpH = s->gpu->height();

        auto getTouchPt = [&](int idx, double& ox, double& oy) {
            ox = static_cast<double>(e->touches[idx].clientX) * scaleX;
            oy = static_cast<double>(e->touches[idx].clientY) * scaleY;
        };

        // Count active touches still on the canvas (for touchend, changed touches are lifted)
        int activeIdx[2] = {-1, -1};
        int activeCount = 0;
        for (int i = 0; i < e->numTouches; ++i) {
            const bool isLifted = (eventType == EMSCRIPTEN_EVENT_TOUCHEND || eventType == EMSCRIPTEN_EVENT_TOUCHCANCEL) &&
                                  e->touches[i].isChanged;
            if (!isLifted) {
                if (activeCount < 2) activeIdx[activeCount] = i;
                ++activeCount;
            }
        }

        if (eventType == EMSCRIPTEN_EVENT_TOUCHSTART) {
            s->touchActive = true;
            if (activeCount == 1) {
                double x = 0.0, y = 0.0;
                getTouchPt(activeIdx[0], x, y);
                s->touchWasMulti = false;
                s->touchDraggingTimeline = false;
                s->touchDownX = x;
                s->touchDownY = y;
                s->touchLastX = x;
                s->touchLastY = y;

                if (s->showHud && increation::ChronicleBridge::isPointInTimelineBar(
                        static_cast<float>(x), static_cast<float>(y),
                        static_cast<float>(vpW), static_cast<float>(vpH))) {
                    const int tab = increation::ChronicleBridge::hitTestEraTab(
                        static_cast<float>(x), static_cast<float>(y),
                        static_cast<float>(vpW), static_cast<float>(vpH));
                    if (tab >= 0) {
                        s->genesisAutoPlay = false;
                        s->bridge->setEraZoomIndex(tab, true);
                        if (tab == 0 && s->controller->camera().altitudeM < 5000000.0) {
                            s->controller->flyTo(12.0, 20.0, 11800000.0, 0.0, 0.0, 1.3);
                        }
                        s->yearDirty = true;
                        s->routesDirty = true;
                        s->touchDraggingTimeline = true;
                    } else {
                        s->genesisAutoPlay = false;
                        s->touchDraggingTimeline = true;
                        if (s->bridge->setOrderKey(s->bridge->orderKeyFromTimelineX(
                                static_cast<float>(x), static_cast<float>(vpW), static_cast<float>(vpH)))) {
                            s->yearDirty = true;
                            s->routesDirty = true;
                        }
                    }
                }
            } else if (activeCount >= 2) {
                double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
                getTouchPt(activeIdx[0], x0, y0);
                getTouchPt(activeIdx[1], x1, y1);
                s->touchWasMulti = true;
                s->touchDraggingTimeline = false;
                s->pinchLastDist = std::max(1.0, std::hypot(x1 - x0, y1 - y0));
                s->pinchLastMidX = 0.5 * (x0 + x1);
                s->pinchLastMidY = 0.5 * (y0 + y1);
                s->pinchLastAngle = std::atan2(y1 - y0, x1 - x0);
                s->pinchAccumRotDeg = 0.0;
                s->pinchRotUnlocked = false;
            }
            return EM_TRUE;
        }

        if (eventType == EMSCRIPTEN_EVENT_TOUCHMOVE) {
            if (activeCount == 1) {
                double x = 0.0, y = 0.0;
                getTouchPt(activeIdx[0], x, y);
                if (s->touchDraggingTimeline) {
                    if (s->bridge->setOrderKey(s->bridge->orderKeyFromTimelineX(
                            static_cast<float>(x), static_cast<float>(vpW), static_cast<float>(vpH)))) {
                        s->yearDirty = true;
                        s->routesDirty = true;
                    }
                } else {
                    const double dx = x - s->touchLastX;
                    const double dy = y - s->touchLastY;
                    s->controller->panByPixels(dx, dy, vpW, vpH);
                }
                s->touchLastX = x;
                s->touchLastY = y;
            } else if (activeCount >= 2) {
                double x0 = 0.0, y0 = 0.0, x1 = 0.0, y1 = 0.0;
                getTouchPt(activeIdx[0], x0, y0);
                getTouchPt(activeIdx[1], x1, y1);
                const double dist = std::max(1.0, std::hypot(x1 - x0, y1 - y0));
                const double midX = 0.5 * (x0 + x1);
                const double midY = 0.5 * (y0 + y1);
                const double angle = std::atan2(y1 - y0, x1 - x0);

                if (s->pinchLastDist > 1.0) {
                    const double scaleFactor = std::clamp(dist / s->pinchLastDist, 0.5, 2.0);
                    s->controller->zoomByScale(scaleFactor);
                    s->controller->panByPixels(midX - s->pinchLastMidX, midY - s->pinchLastMidY, vpW, vpH);

                    double dAng = angle - s->pinchLastAngle;
                    constexpr double kPi = 3.14159265358979323846;
                    while (dAng > kPi) dAng -= 2.0 * kPi;
                    while (dAng < -kPi) dAng += 2.0 * kPi;
                    const double dAngDeg = dAng * (180.0 / kPi);
                    s->pinchAccumRotDeg += dAngDeg;
                    if (!s->pinchRotUnlocked && std::abs(s->pinchAccumRotDeg) > 10.0) {
                        s->pinchRotUnlocked = true;
                    }
                    if (s->pinchRotUnlocked) {
                        s->controller->orbitByDegrees(-dAngDeg, 0.0);
                    }
                }
                s->pinchLastDist = dist;
                s->pinchLastMidX = midX;
                s->pinchLastMidY = midY;
                s->pinchLastAngle = angle;
            }
            return EM_TRUE;
        }

        if (eventType == EMSCRIPTEN_EVENT_TOUCHEND || eventType == EMSCRIPTEN_EVENT_TOUCHCANCEL) {
            if (activeCount == 1) {
                // Smooth handoff from 2-finger pinch back to 1-finger pan
                double x = 0.0, y = 0.0;
                getTouchPt(activeIdx[0], x, y);
                s->touchLastX = x;
                s->touchLastY = y;
                s->pinchLastDist = 0.0;
            } else if (activeCount == 0) {
                if (eventType == EMSCRIPTEN_EVENT_TOUCHEND && !s->touchWasMulti && !s->touchDraggingTimeline) {
                    double endX = s->touchLastX;
                    double endY = s->touchLastY;
                    if (e->numTouches > 0) {
                        getTouchPt(0, endX, endY);
                    }
                    const double moved = std::hypot(endX - s->touchDownX, endY - s->touchDownY);
                    const double tapSlop = 16.0 * std::max(scaleX, 1.0);
                    if (moved < tapSlop) {
                        seas::ChronicleCardHud hitCard{};
                        if (s->bridge->hitTestPoi(static_cast<float>(endX), static_cast<float>(endY),
                                                  vpW, vpH,
                                                  s->baseTerrain->isReady() ? s->baseTerrain : nullptr,
                                                  s->tileTerrain->isReady() ? s->tileTerrain : nullptr,
                                                  s->controller->camera(), hitCard)) {
                            s->card = hitCard;
                        } else if (s->card.visible) {
                            s->card.visible = false;
                        }
                    }
                }
                s->touchActive = false;
                s->touchDraggingTimeline = false;
                s->touchWasMulti = false;
                s->pinchLastDist = 0.0;
            }
            return EM_TRUE;
        }

        return EM_FALSE;
    };

    emscripten_set_touchstart_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, &app, EM_TRUE, handleTouchEvent);
    emscripten_set_touchmove_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, &app, EM_TRUE, handleTouchEvent);
    emscripten_set_touchend_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, &app, EM_TRUE, handleTouchEvent);
    emscripten_set_touchcancel_callback(EMSCRIPTEN_EVENT_TARGET_WINDOW, &app, EM_TRUE, handleTouchEvent);
#endif

    glfwSetCharCallback(win, [](GLFWwindow* w, unsigned int codepoint) {
        auto* s = static_cast<InteractiveAppState*>(glfwGetWindowUserPointer(w));
        if (!s || !s->paletteOpen) return;
        if (codepoint >= 32 && codepoint < 127 && s->paletteQuery.size() < 48) {
            s->paletteQuery.push_back(static_cast<char>(codepoint));
            s->refreshPaletteHits();
        }
    });

    glfwSetKeyCallback(win, [](GLFWwindow* w, int key, int, int action, int mods) {
        auto* s = static_cast<InteractiveAppState*>(glfwGetWindowUserPointer(w));
        if (!s || (action != GLFW_PRESS && action != GLFW_REPEAT)) return;

        const bool ctrl = (mods & GLFW_MOD_CONTROL) != 0;
        const bool shift = (mods & GLFW_MOD_SHIFT) != 0;

        if (ctrl && (key == GLFW_KEY_K || key == GLFW_KEY_P) && action == GLFW_PRESS) {
            s->paletteOpen = !s->paletteOpen;
            if (s->paletteOpen) {
                s->paletteQuery.clear();
                s->refreshPaletteHits();
            }
            return;
        }

        if (s->paletteOpen) {
            if (key == GLFW_KEY_ESCAPE) {
                s->paletteOpen = false;
            } else if (key == GLFW_KEY_BACKSPACE && !s->paletteQuery.empty()) {
                s->paletteQuery.pop_back();
                s->refreshPaletteHits();
            } else if (key == GLFW_KEY_UP && !s->paletteHits.empty()) {
                s->paletteSelected = (s->paletteSelected - 1 + static_cast<int>(s->paletteHits.size())) %
                                     static_cast<int>(s->paletteHits.size());
            } else if (key == GLFW_KEY_DOWN && !s->paletteHits.empty()) {
                s->paletteSelected = (s->paletteSelected + 1) % static_cast<int>(s->paletteHits.size());
            } else if (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) {
                s->executePaletteSelection();
            }
            return;
        }

        if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS) {
            if (s->card.visible) s->card.visible = false;
        } else if (key == GLFW_KEY_MINUS || key == GLFW_KEY_LEFT_BRACKET) {
            if (s->bridge->stepYear(shift ? -1 : -10)) { s->yearDirty = true; s->routesDirty = true; }
        } else if (key == GLFW_KEY_EQUAL || key == GLFW_KEY_RIGHT_BRACKET) {
            if (s->bridge->stepYear(shift ? 1 : 10)) { s->yearDirty = true; s->routesDirty = true; }
        } else if (key == GLFW_KEY_COMMA) {
            if (s->bridge->stepYear(-100)) { s->yearDirty = true; s->routesDirty = true; }
        } else if (key == GLFW_KEY_PERIOD) {
            if (s->bridge->stepYear(100)) { s->yearDirty = true; s->routesDirty = true; }
        } else if (key == GLFW_KEY_0 && action == GLFW_PRESS) {
            if (s->bridge->setYear(-960)) { s->yearDirty = true; s->routesDirty = true; }
            s->showToast("Jumped to 960 BCE (United Monarchy)");
        } else if (key == GLFW_KEY_G && action == GLFW_PRESS) {
            s->genesisAutoPlay = !s->genesisAutoPlay;
            if (s->genesisAutoPlay) {
                s->bridge->setEraZoomIndex(0, false);
                if (s->bridge->currentOrderKey() >= increation::ChronoTimeline::kOrderCalendarStart - 5.0) {
                    s->bridge->setOrderKey(0.0, true);
                }
                s->controller->flyTo(12.0, 20.0, 11800000.0, 0.0, 0.0, 1.4);
                s->yearDirty = true;
                s->routesDirty = true;
                s->showToast("Animating Creation -> Pangaea -> Modern Continents ([G] to pause)", 3.2);
            } else {
                s->showToast("Genesis animation paused", 1.8);
            }
        } else if (key == GLFW_KEY_R && action == GLFW_PRESS) {
            s->controller->resetToDefault();
            s->showToast("Camera reset to Levant overview");
        } else if (key == GLFW_KEY_B && action == GLFW_PRESS) {
            s->showEmpires = !s->showEmpires;
            s->routesDirty = true;
            s->showToast(s->showEmpires ? "Empire borders: ON" : "Empire borders: OFF");
        } else if (key == GLFW_KEY_J && action == GLFW_PRESS) {
            s->showRoutes = !s->showRoutes;
            s->routesDirty = true;
            s->showToast(s->showRoutes ? "Journeys & routes: ON" : "Journeys & routes: OFF");
        } else if (key == GLFW_KEY_H && action == GLFW_PRESS) {
            s->showHud = !s->showHud;
        } else if (key == GLFW_KEY_T && action == GLFW_PRESS) {
            s->showTiltShift = !s->showTiltShift;
            s->showToast(s->showTiltShift ? "Tilt-shift focus: ON" : "Tilt-shift focus: OFF");
        } else if (key == GLFW_KEY_K && action == GLFW_PRESS) {
            const std::string snippet = s->controller->formatKeyframeJson(s->bridge->currentYear());
            std::cout << "\n[Increation Keyframe Capture]\n" << snippet << "\n";
            glfwSetClipboardString(w, snippet.c_str());
            s->showToast("Camera + Year keyframe copied to clipboard & stdout");
        } else if (key == GLFW_KEY_SPACE && action == GLFW_PRESS && s->storyMode) {
            if (s->storyPausedAtStop) {
                ++s->nextPauseIdx;
                s->storyPausedAtStop = false;
                s->storyPlaying = true;
                s->storyPromptText.clear();
            } else if (s->storyTimeSec >= s->liveTimeline->totalDurationSec - 0.05) {
                s->storyTimeSec = 0.0;
                s->nextPauseIdx = 0;
                s->storyPausedAtStop = false;
                s->storyPlaying = true;
                s->storyPromptText.clear();
                s->showToast("Replaying story from start", 2.0);
            } else {
                s->storyPlaying = !s->storyPlaying;
                if (!s->storyPlaying) {
                    s->storyPromptText = "Story Paused (Free Explore)  |  [Space] Resume  |  [F5] Reload";
                } else {
                    s->storyPromptText.clear();
                }
            }
        } else if (key == GLFW_KEY_F5 && action == GLFW_PRESS) {
            if (s->onReloadScript) s->onReloadScript();
        }
    });

    std::cout << "[Increation] Interactive True-Scale Map Explorer Ready:\n"
              << "  - Left-Drag: Pan | Right-Drag (or Shift+Drag): Orbit/Tilt | Scroll: Log Zoom (Valley <-> Globe)\n"
              << "  - Ctrl+K: Search Cities, Biblical Events, Journeys, or Years | Click Pin: Chronicle Card\n"
              << "  - Timeline: Drag Bottom Bar / Era Tabs | -/+ (+/-10y), Shift -/+ (+/-1y), ,/. (+/-100y)\n"
              << "  - B: Toggle Empire Borders | J: Toggle Journeys | T: Toggle Tilt-Shift | H: Clean Map Mode | K: Copy Camera Keyframe JSON\n";

    auto prevTime = std::chrono::steady_clock::now();
    const auto startTime = prevTime;

    auto tickInteractiveFrame = [&]() {
        gpu.pollEvents();
        const auto now = std::chrono::steady_clock::now();
        const double dtSec = std::clamp(std::chrono::duration<double>(now - prevTime).count(), 0.0, 0.1);
        const double elapsed = std::chrono::duration<double>(now - startTime).count();
        prevTime = now;

        if (!app.paletteOpen && !(app.storyMode && app.storyPlaying)) {
            controller.update(
                dtSec,
                glfwGetKey(win, GLFW_KEY_W) == GLFW_PRESS || glfwGetKey(win, GLFW_KEY_UP) == GLFW_PRESS,
                glfwGetKey(win, GLFW_KEY_S) == GLFW_PRESS || glfwGetKey(win, GLFW_KEY_DOWN) == GLFW_PRESS,
                glfwGetKey(win, GLFW_KEY_A) == GLFW_PRESS || glfwGetKey(win, GLFW_KEY_LEFT) == GLFW_PRESS,
                glfwGetKey(win, GLFW_KEY_D) == GLFW_PRESS || glfwGetKey(win, GLFW_KEY_RIGHT) == GLFW_PRESS,
                glfwGetKey(win, GLFW_KEY_Q) == GLFW_PRESS,
                glfwGetKey(win, GLFW_KEY_E) == GLFW_PRESS,
                glfwGetKey(win, GLFW_KEY_PAGE_UP) == GLFW_PRESS,
                glfwGetKey(win, GLFW_KEY_PAGE_DOWN) == GLFW_PRESS);
        }

        // Advance interactive Eatscript guided story playback
        if (app.storyMode && app.storyPlaying) {
            app.storyTimeSec += dtSec;
            if (app.nextPauseIdx < timeline.pausePoints.size() &&
                app.storyTimeSec >= timeline.pausePoints[app.nextPauseIdx].timeSec) {
                app.storyTimeSec = timeline.pausePoints[app.nextPauseIdx].timeSec;
                app.storyPlaying = false;
                app.storyPausedAtStop = true;
                app.storyPromptText = timeline.pausePoints[app.nextPauseIdx].prompt + "  |  [F5] Reload";
            } else if (app.storyTimeSec >= timeline.totalDurationSec) {
                app.storyTimeSec = timeline.totalDurationSec;
                app.storyPlaying = false;
                app.storyPausedAtStop = false;
                app.storyPromptText = "Story complete  |  [Space] Replay  |  [F5] Reload";
            }

            if (!timeline.cameraTrack.empty()) {
                controller.setImmediate(timeline.evaluateCamera(app.storyTimeSec));
            }
            if (!timeline.yearTrack.empty()) {
                const int32_t sy = timeline.evaluateHistoricalYear(app.storyTimeSec);
                if (bridge.isLoaded() && sy != bridge.currentYear()) {
                    bridge.setYear(sy, false);
                    app.yearDirty = true;
                    app.routesDirty = true;
                }
            }
        }

        // Smooth Creation -> Pangaea -> Modern Continents playback ([G])
        if (app.genesisAutoPlay && !app.paletteOpen) {
            const double nextKey = bridge.currentOrderKey() + dtSec * 32.0;
            if (nextKey >= increation::ChronoTimeline::kOrderCalendarStart) {
                bridge.setOrderKey(increation::ChronoTimeline::kOrderCalendarStart, true);
                app.genesisAutoPlay = false;
                app.showToast("Reached Pre-Calendar Horizon (~3000 BCE) — Drag timeline toward 853 BCE Qarqar", 3.5);
            } else {
                bridge.setOrderKey(nextKey, false);
            }
            app.yearDirty = true;
            app.routesDirty = true;
        }

        if (app.routesDirty || app.yearDirty) {
            const bool yearChanged = app.yearDirty;
            syncChronicleToGpu(bridge.currentOrderKey(), app.showEmpires, app.showRoutes, app.storyMode);
            app.routesDirty = false;
            app.yearDirty = false;
            if (yearChanged && scriptEngine.isLoaded()) {
                scriptEngine.dispatchYearChanged(bridge.currentYear());
            }
        }

        const double renderTimeSec = app.storyMode ? app.storyTimeSec : elapsed;
        if (scriptEngine.isLoaded()) {
            scriptEngine.dispatchFrame(renderTimeSec, dtSec);
        }

        if (app.toastTimer > 0.0) {
            app.toastTimer = std::max(0.0, app.toastTimer - dtSec);
            if (app.toastTimer <= 0.0) app.toastText.clear();
        }

        const auto& cam = controller.camera();
        const auto& cp = bridge.chronoPoint();
        seas::InteractiveHudState hud{};
        hud.showInteractiveChrome = app.showHud;
        hud.showYearBadge = true;
        hud.currentYear = bridge.currentYear();
        hud.yearText = cp.badgeText.empty() ? increation::ChronicleBridge::formatYear(bridge.currentYear()) : cp.badgeText;
        hud.eraTitle = cp.eraSubtitle.empty() ? increation::ChronicleBridge::eraTitleForYear(bridge.currentYear()) : cp.eraSubtitle;
        hud.isPrimordial = cp.isPrimordial();

        const auto& ez = increation::ChronicleBridge::eraZoomRange(bridge.eraZoomIndex());
        hud.timelineFraction = bridge.timelineFractionForOrderKey(bridge.currentOrderKey());
        if (increation::ChronoTimeline::kOrderCalendarStart > ez.minOrderKey &&
            increation::ChronoTimeline::kOrderCalendarStart < ez.maxOrderKey) {
            hud.horizonFraction = bridge.timelineFractionForOrderKey(increation::ChronoTimeline::kOrderCalendarStart);
        }
        const double qarqarKey = increation::ChronoTimeline::orderKeyFromYear(increation::ChronoTimeline::kAnchoredHistoryYear);
        if (qarqarKey > ez.minOrderKey && qarqarKey < ez.maxOrderKey) {
            hud.anchorFraction = bridge.timelineFractionForOrderKey(qarqarKey);
        }
        hud.eraZoomIndex = bridge.eraZoomIndex();
        for (int i = 0; i < increation::ChronicleBridge::kEraZoomCount; ++i) {
            hud.eraTabLabels.push_back(increation::ChronicleBridge::eraZoomRange(i).shortLabel);
        }

        {
            std::ostringstream oss;
            oss << std::fixed << std::setprecision(2)
                << cam.lat << "N, " << cam.lon << "E  |  Alt "
                << std::setprecision(0) << (cam.altitudeM * 0.001) << " km";
            if (tileTerrain.isReady()) {
                oss << "  |  Z" << tileTerrain.activeZoom()
                    << " (" << tileTerrain.cachedTileCount() << " tiles)";
            }
            oss << "  |  [Ctrl+K] Search  [K] Keyframe";
            hud.telemetryText = oss.str();
        }
        hud.toastText = app.toastText;
        hud.storyPromptText = app.storyPromptText;
        hud.card = app.card;

        hud.palette.open = app.paletteOpen;
        hud.palette.query = app.paletteQuery;
        hud.palette.placeholder = "Search cities, biblical events, journeys, or years (e.g. 586 bce)...";
        hud.palette.selectedIndex = app.paletteSelected;
        for (const auto& h : app.paletteHits) {
            hud.palette.items.push_back({h.category, h.title, h.subtitle});
        }

        tiltShiftEnabled = app.showTiltShift;
        renderFullFrame(cam, renderTimeSec, &hud);
    };

#ifdef __EMSCRIPTEN__
    auto* webTick = new std::function<void()>(tickInteractiveFrame);
    emscripten_set_main_loop_arg(
        [](void* arg) { (*static_cast<std::function<void()>*>(arg))(); },
        webTick,
        0,
        true);
#else
    while (!gpu.shouldClose()) {
        tickInteractiveFrame();
    }
#endif

    overlayPass.shutdown();
    postFx.shutdown();
    crossPass.shutdown();
    ribbonPass.shutdown();
    insetTerrain.shutdown();
    baseTerrain.shutdown();
    tileTerrain.shutdown();
    globePass.shutdown();
    gpu.shutdown();
    return 0;
}
