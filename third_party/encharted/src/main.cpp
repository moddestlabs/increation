#include "encharted/chart_world.hpp"
#include "encharted/script_bindings.hpp"
#include "encharted/audio_foley.hpp"
#include "encharted/chart_renderer.hpp"
#include <iostream>
#include <filesystem>
#include <string>

int main(int argc, char** argv) {
    std::string scriptPath = "scenes/continental_overworld.eats";
    std::string outputPngPath;
    uint32_t width = 1280;
    uint32_t height = 720;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "--render-png" || arg == "--snapshot") && i + 1 < argc) {
            outputPngPath = argv[++i];
        } else if (arg == "--script" && i + 1 < argc) {
            scriptPath = argv[++i];
        } else if (arg == "--width" && i + 1 < argc) {
            width = static_cast<uint32_t>(std::stoul(argv[++i]));
        } else if (arg == "--height" && i + 1 < argc) {
            height = static_cast<uint32_t>(std::stoul(argv[++i]));
        }
    }

#if defined(__EMSCRIPTEN__)
    static encharted::ChartWorld world;
    static encharted::ChartScriptEngine scriptEngine(world);
#else
    encharted::ChartWorld world;
    encharted::ChartScriptEngine scriptEngine(world);
#endif

    if (std::filesystem::exists(scriptPath)) {
        std::cout << "[Encharted] Executing Eatscript cartography recipe: " << scriptPath << "\n";
        if (!scriptEngine.executeFile(scriptPath)) {
            std::cerr << "[Encharted] Eatscript error: " << scriptEngine.lastError() << "\n";
            world.buildContinentalPangaea(2026u);
        }
    } else {
        std::cout << "[Encharted] Building default Continental Pangaea (Imperial Crossroads) 2.5D Living Cartography World...\n";
        world.buildContinentalPangaea(2026u);
    }

    encharted::ChartStats stats = world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
    uint32_t totalTris = stats.mapSurfaceTriangles + stats.bannerGlyphTriangles + stats.standeeCount * 2u;
    std::cout << "[Encharted] 2.5D Living Cartography World compiled:\n"
              << "  - Procedural 32-Layer InkCanvas Atlas     : " << stats.atlasGenTimeMs << " ms\n"
              << "  - 3D Tabletop Parchment Relief Triangles  : " << stats.mapSurfaceTriangles << "\n"
              << "  - 3D Curved Calligraphic Banner Triangles : " << stats.bannerGlyphTriangles << "\n"
              << "  - 2.5D Paper-Cutout Standee Entities      : " << stats.standeeCount << "\n"
              << "  - Map-Surface Combat / Quest Telegraphs   : " << stats.telegraphCount << "\n"
              << "  - Total Scene Triangles                   : " << totalTris << "\n";

    if (!outputPngPath.empty()) {
        std::cout << "[Encharted] Rendering WebGPU 2.5D Living Cartography frame (" << width << "x" << height << ") -> " << outputPngPath << " ...\n";
        if (encharted::ChartRenderer::renderToPng(world, width, height, outputPngPath)) {
            std::cout << "[Encharted] Successfully wrote " << outputPngPath << "\n";
            return 0;
        } else {
            std::cerr << "[Encharted] Failed to render PNG.\n";
            return 1;
        }
    }

#if defined(__EMSCRIPTEN__)
    static encharted::AudioFoleyEngine foley;
#else
    encharted::AudioFoleyEngine foley;
#endif
    foley.init(true);
    return encharted::ChartRenderer::runInteractiveWindow(world, scriptEngine, scriptPath, foley, width, height);
}
