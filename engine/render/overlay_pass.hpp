#pragma once

#include "core/timeline.hpp"
#include "core/wgpu_context.hpp"
#include "render/globe_pass.hpp"
#include "render/terrain_pass.hpp"
#include "render/tile_terrain_pass.hpp"
#include "text/text_engine.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace increation {

struct ChronicleCardHud {
    bool visible = false;
    std::string title;
    std::string subtitle;
    std::string badge;
    std::string body;
    std::string footer;
};

struct CommandPaletteItemHud {
    std::string category;
    std::string title;
    std::string subtitle;
};

struct CommandPaletteHud {
    bool open = false;
    std::string query;
    int selectedIndex = 0;
    std::vector<CommandPaletteItemHud> items;
};

struct InteractiveHudState {
    bool showInteractiveChrome = false;
    bool showYearBadge = true;
    std::string yearText;
    std::string eraTitle;
    std::string telemetryText;
    std::string toastText;
    std::string storyPromptText;

    int32_t currentYear = -960;
    int32_t timelineMinYear = -3000;
    int32_t timelineMaxYear = 100;
    float timelineFraction = -1.0f; // Normalized [0..1] scrubber position (supports primordial + calendar)
    float horizonFraction = -1.0f;  // Optional [0..1] marker for Unknown -> Calendar horizon (~3000 BCE)
    float anchorFraction = -1.0f;   // Optional [0..1] marker for 853 BCE Battle of Qarqar anchor
    bool isPrimordial = false;
    int eraZoomIndex = 0;
    std::vector<std::string> eraTabLabels;

    ChronicleCardHud card;
    CommandPaletteHud palette;
};

class OverlayPass {
public:
    OverlayPass() = default;
    ~OverlayPass();

    OverlayPass(const OverlayPass&) = delete;
    OverlayPass& operator=(const OverlayPass&) = delete;

    bool initialize(WgpuContext& gpu,
                    TextEngine& textEngine,
                    const std::string& shaderDir,
                    const std::string& styleFontDir);

    void shutdown();

    void render(WgpuContext& gpu,
                TextEngine& textEngine,
                const TerrainPass* terrain,
                const TileTerrainPass* tileTerrain,
                const Timeline& timeline,
                WGPUCommandEncoder encoder,
                WGPUTextureView colorTarget,
                WGPUTextureView msaaView,
                const CameraState& camera,
                double timeSec,
                const InteractiveHudState* hud = nullptr);

    bool isReady() const { return ready_; }

private:
    struct Vertex2D {
        float x, y;
        float u, v;
        float r, g, b, a;
        float mode;
    };

    void pushQuad(float x0, float y0, float x1, float y1,
                  float u0, float v0, float u1, float v1,
                  float r, float g, float b, float a, float mode);

    void pushSolidRect(float x, float y, float w, float h,
                       float r, float g, float b, float a);

    void pushGradientRect(float x, float y, float w, float h,
                          float r, float g, float b, float aTop, float aBot);

    void pushText(TextEngine& textEngine, FontId fontId, float fontSizePx,
                  const std::string& utf8, float x, float y,
                  float r, float g, float b, float a,
                  float trackingEm = 0.0f, bool centerX = false);

    void syncAtlasToGpu(WgpuContext& gpu, TextEngine& textEngine);

    bool ready_ = false;
    FontId primaryFont_ = kInvalidFontId;
    FontId scriptFont_ = kInvalidFontId;

    WGPUBuffer uniformBuf_ = nullptr;
    WGPUBuffer vertexBuf_ = nullptr;
    size_t vertexBufCapacity_ = 0;

    WGPUTexture atlasTex_ = nullptr;
    WGPUTextureView atlasView_ = nullptr;
    WGPUSampler sampler_ = nullptr;

    WGPUBindGroupLayout bindGroupLayout_ = nullptr;
    WGPUBindGroup bindGroup_ = nullptr;
    WGPURenderPipeline pipeline_ = nullptr;

    std::vector<Vertex2D> verts_;
};

} // namespace increation
