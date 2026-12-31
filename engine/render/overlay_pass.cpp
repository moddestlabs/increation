#include "render/overlay_pass.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace increation {

namespace {

std::string readTextFile(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) return {};
    std::ostringstream oss;
    oss << ifs.rdbuf();
    return oss.str();
}

WGPUStringView makeStrView(const std::string& s) {
    return WGPUStringView{s.data(), s.size()};
}

WGPUStringView makeStrViewLit(const char* s) {
    return WGPUStringView{s, std::strlen(s)};
}

std::string findFirstExisting(const std::vector<std::string>& candidates) {
    namespace fs = std::filesystem;
    for (const auto& p : candidates) {
        if (!p.empty() && fs::exists(p)) {
            return p;
        }
    }
    return {};
}

bool hasNonAscii(const std::string& s) {
    for (unsigned char c : s) {
        if (c >= 0x80) return true;
    }
    return false;
}

float smoothstepf(float e0, float e1, float x) {
    const float t = std::clamp((x - e0) / std::max(1e-5f, e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

} // namespace

OverlayPass::~OverlayPass() {
    shutdown();
}

bool OverlayPass::initialize(WgpuContext& gpu,
                             TextEngine& textEngine,
                             const std::string& shaderDir,
                             const std::string& styleFontDir) {
    shutdown();

    // Load condensed Latin font (custom OFL in styles/ first, then crisp Windows fallbacks)
    const std::string primaryPath = findFirstExisting({
        styleFontDir + "/BarlowCondensed-SemiBold.ttf",
        styleFontDir + "/primary.ttf",
        "C:/Windows/Fonts/bahnschrift.ttf",
        "C:/Windows/Fonts/seguisb.ttf",
        "C:/Windows/Fonts/arialbd.ttf",
        "C:/Windows/Fonts/arial.ttf"
    });
    const std::string scriptPath = findFirstExisting({
        styleFontDir + "/NotoSans-Regular.ttf",
        styleFontDir + "/script.ttf",
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
        "C:/Windows/Fonts/times.ttf"
    });

    if (!primaryPath.empty()) {
        primaryFont_ = textEngine.loadFont(primaryPath);
        std::cout << "[Increation Overlay] Primary font: " << primaryPath << "\n";
    }
    if (!scriptPath.empty()) {
        scriptFont_ = textEngine.loadFont(scriptPath);
        std::cout << "[Increation Overlay] Script font (Greek/Hebrew): " << scriptPath << "\n";
    }
    if (scriptFont_ == kInvalidFontId) {
        scriptFont_ = primaryFont_;
    }

    const std::string code = readTextFile(shaderDir + "/overlay2d.wgsl");
    if (code.empty()) {
        std::cerr << "[Increation Overlay] Missing overlay2d.wgsl\n";
        return false;
    }

    WGPUShaderSourceWGSL wgsl{};
    wgsl.chain.sType = WGPUSType_ShaderSourceWGSL;
    wgsl.code = makeStrView(code);
    WGPUShaderModuleDescriptor smd{};
    smd.nextInChain = &wgsl.chain;
    smd.label = makeStrViewLit("overlay2d");
    WGPUShaderModule mod = wgpuDeviceCreateShaderModule(gpu.device(), &smd);
    if (!mod) return false;

    // Atlas texture (R8Unorm matching TextEngine)
    const uint32_t as = textEngine.atlasSize();
    {
        WGPUTextureDescriptor td{};
        td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        td.dimension = WGPUTextureDimension_2D;
        td.size = {as, as, 1};
        td.format = WGPUTextureFormat_R8Unorm;
        td.mipLevelCount = 1;
        td.sampleCount = 1;
        atlasTex_ = wgpuDeviceCreateTexture(gpu.device(), &td);
        atlasView_ = wgpuTextureCreateView(atlasTex_, nullptr);
    }

    {
        WGPUSamplerDescriptor sd{};
        sd.addressModeU = WGPUAddressMode_ClampToEdge;
        sd.addressModeV = WGPUAddressMode_ClampToEdge;
        sd.addressModeW = WGPUAddressMode_ClampToEdge;
        sd.magFilter = WGPUFilterMode_Linear;
        sd.minFilter = WGPUFilterMode_Linear;
        sd.mipmapFilter = WGPUMipmapFilterMode_Linear;
        sd.maxAnisotropy = 1;
        sampler_ = wgpuDeviceCreateSampler(gpu.device(), &sd);
    }

    {
        WGPUBufferDescriptor ubd{};
        ubd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        ubd.size = sizeof(float) * 4u;
        uniformBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &ubd);
    }

    WGPUBindGroupLayoutEntry entries[3]{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Vertex;
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;

    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Fragment;
    entries[1].texture.sampleType = WGPUTextureSampleType_Float;
    entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;

    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Fragment;
    entries[2].sampler.type = WGPUSamplerBindingType_Filtering;

    WGPUBindGroupLayoutDescriptor bgld{};
    bgld.entryCount = 3;
    bgld.entries = entries;
    bindGroupLayout_ = wgpuDeviceCreateBindGroupLayout(gpu.device(), &bgld);

    WGPUBindGroupEntry bgEntries[3]{};
    bgEntries[0].binding = 0; bgEntries[0].buffer = uniformBuf_; bgEntries[0].size = sizeof(float) * 4u;
    bgEntries[1].binding = 1; bgEntries[1].textureView = atlasView_;
    bgEntries[2].binding = 2; bgEntries[2].sampler = sampler_;

    WGPUBindGroupDescriptor bgd{};
    bgd.layout = bindGroupLayout_;
    bgd.entryCount = 3;
    bgd.entries = bgEntries;
    bindGroup_ = wgpuDeviceCreateBindGroup(gpu.device(), &bgd);

    WGPUPipelineLayoutDescriptor pld{};
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &bindGroupLayout_;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(gpu.device(), &pld);

    WGPUVertexAttribute attrs[4]{};
    attrs[0].format = WGPUVertexFormat_Float32x2; attrs[0].offset = 0;                 attrs[0].shaderLocation = 0;
    attrs[1].format = WGPUVertexFormat_Float32x2; attrs[1].offset = sizeof(float) * 2; attrs[1].shaderLocation = 1;
    attrs[2].format = WGPUVertexFormat_Float32x4; attrs[2].offset = sizeof(float) * 4; attrs[2].shaderLocation = 2;
    attrs[3].format = WGPUVertexFormat_Float32;   attrs[3].offset = sizeof(float) * 8; attrs[3].shaderLocation = 3;

    WGPUVertexBufferLayout vbl{};
    vbl.arrayStride = sizeof(Vertex2D);
    vbl.stepMode = WGPUVertexStepMode_Vertex;
    vbl.attributeCount = 4;
    vbl.attributes = attrs;

    WGPUBlendState blend{};
    blend.color.operation = WGPUBlendOperation_Add;
    blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
    blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    blend.alpha.operation = WGPUBlendOperation_Add;
    blend.alpha.srcFactor = WGPUBlendFactor_One;
    blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;

    WGPUColorTargetState colorTarget{};
    colorTarget.format = gpu.colorFormat();
    colorTarget.blend = &blend;
    colorTarget.writeMask = WGPUColorWriteMask_All;

    WGPUFragmentState frag{};
    frag.module = mod;
    frag.entryPoint = makeStrViewLit("fs_main");
    frag.targetCount = 1;
    frag.targets = &colorTarget;

    WGPURenderPipelineDescriptor rpd{};
    rpd.layout = pl;
    rpd.vertex.module = mod;
    rpd.vertex.entryPoint = makeStrViewLit("vs_main");
    rpd.vertex.bufferCount = 1;
    rpd.vertex.buffers = &vbl;
    rpd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    rpd.primitive.cullMode = WGPUCullMode_None;
    rpd.multisample.count = gpu.msaaSamples();
    rpd.multisample.mask = 0xFFFFFFFFu;
    rpd.fragment = &frag;

    pipeline_ = wgpuDeviceCreateRenderPipeline(gpu.device(), &rpd);

    wgpuPipelineLayoutRelease(pl);
    wgpuShaderModuleRelease(mod);

    ready_ = (pipeline_ != nullptr);
    return ready_;
}

void OverlayPass::pushQuad(float x0, float y0, float x1, float y1,
                           float u0, float v0, float u1, float v1,
                           float r, float g, float b, float a, float mode) {
    verts_.push_back({x0, y0, u0, v0, r, g, b, a, mode});
    verts_.push_back({x1, y0, u1, v0, r, g, b, a, mode});
    verts_.push_back({x0, y1, u0, v1, r, g, b, a, mode});
    verts_.push_back({x1, y0, u1, v0, r, g, b, a, mode});
    verts_.push_back({x1, y1, u1, v1, r, g, b, a, mode});
    verts_.push_back({x0, y1, u0, v1, r, g, b, a, mode});
}

void OverlayPass::pushSolidRect(float x, float y, float w, float h,
                                float r, float g, float b, float a) {
    pushQuad(x, y, x + w, y + h, 0.0f, 0.0f, 1.0f, 1.0f, r, g, b, a, 0.0f);
}

void OverlayPass::pushGradientRect(float x, float y, float w, float h,
                                   float r, float g, float b, float aTop, float aBot) {
    verts_.push_back({x,     y,     0, 0, r, g, b, aTop, 0.0f});
    verts_.push_back({x + w, y,     1, 0, r, g, b, aTop, 0.0f});
    verts_.push_back({x,     y + h, 0, 1, r, g, b, aBot, 0.0f});
    verts_.push_back({x + w, y,     1, 0, r, g, b, aTop, 0.0f});
    verts_.push_back({x + w, y + h, 1, 1, r, g, b, aBot, 0.0f});
    verts_.push_back({x,     y + h, 0, 1, r, g, b, aBot, 0.0f});
}

void OverlayPass::pushText(TextEngine& textEngine, FontId fontId, float fontSizePx,
                           const std::string& utf8, float x, float y,
                           float r, float g, float b, float a,
                           float trackingEm, bool centerX) {
    if (fontId == kInvalidFontId || utf8.empty() || a <= 0.005f) return;

    ShapedRun run;
    if (!textEngine.shape(fontId, fontSizePx, utf8, run, trackingEm)) return;

    const float invAtlas = 1.0f / static_cast<float>(textEngine.atlasSize());
    float penX = centerX ? (x - run.totalWidth * 0.5f) : x;
    float penY = y;

    for (const auto& sg : run.glyphs) {
        AtlasGlyph ag;
        if (textEngine.getOrRasterizeGlyph(fontId, fontSizePx, sg.glyphIndex, ag) &&
            ag.width > 0 && ag.height > 0) {
            const float gx0 = penX + sg.xOffset + static_cast<float>(ag.bearingX);
            const float gy0 = penY - sg.yOffset - static_cast<float>(ag.bearingY);
            const float gx1 = gx0 + static_cast<float>(ag.width);
            const float gy1 = gy0 + static_cast<float>(ag.height);

            const float u0 = static_cast<float>(ag.atlasX) * invAtlas;
            const float v0 = static_cast<float>(ag.atlasY) * invAtlas;
            const float u1 = static_cast<float>(ag.atlasX + ag.width) * invAtlas;
            const float v1 = static_cast<float>(ag.atlasY + ag.height) * invAtlas;
            pushQuad(gx0, gy0, gx1, gy1, u0, v0, u1, v1, r, g, b, a, 1.0f);
        }
        penX += sg.xAdvance;
        penY -= sg.yAdvance;
    }
}

void OverlayPass::syncAtlasToGpu(WgpuContext& gpu, TextEngine& textEngine) {
    if (!textEngine.atlasDirty() || !atlasTex_) return;
    const uint32_t as = textEngine.atlasSize();
    WGPUTexelCopyTextureInfo dst{};
    dst.texture = atlasTex_;
    dst.aspect = WGPUTextureAspect_All;
    WGPUTexelCopyBufferLayout layout{};
    layout.bytesPerRow = as;
    layout.rowsPerImage = as;
    WGPUExtent3D extent{as, as, 1};
    wgpuQueueWriteTexture(gpu.queue(), &dst, textEngine.atlasPixels().data(),
                          textEngine.atlasPixels().size(), &layout, &extent);
    textEngine.clearAtlasDirty();
}

void OverlayPass::render(WgpuContext& gpu,
                         TextEngine& textEngine,
                         const TerrainPass* terrain,
                         const TileTerrainPass* tileTerrain,
                         const Timeline& timeline,
                         WGPUCommandEncoder encoder,
                         WGPUTextureView colorTarget,
                         WGPUTextureView msaaView,
                         const CameraState& camera,
                         double timeSec,
                         const InteractiveHudState* hud) {
    if (!ready_) return;

    const float W = static_cast<float>(gpu.width());
    const float H = static_cast<float>(gpu.height());
    const float uiScale = H / 1080.0f; // Scales seamlessly from 1080p to 4K (2.0x)

    verts_.clear();

    // 1. World -> Screen projected Map Labels & Pins (STYLE.md §4)
    // Uses exact spherical projection in globe view and tile/regional projection in terrain view.
    const bool useGlobeProj = (camera.globeBlend >= 0.5);
    const bool hasMapProj = useGlobeProj ||
                            (tileTerrain && tileTerrain->isReady()) ||
                            (terrain && terrain->isReady());
    if (hasMapProj) {
        for (const auto& lbl : timeline.labels) {
            if (timeSec < lbl.appearSec) continue;

            const float appearFade = smoothstepf(0.0f, 0.7f, static_cast<float>(timeSec - lbl.appearSec));
            // Height-based LOD fade
            const float alt = static_cast<float>(camera.altitudeM);
            float lodFade = 1.0f;
            if (lbl.minAltM > 0.0) {
                lodFade *= smoothstepf(static_cast<float>(lbl.minAltM * 0.75), static_cast<float>(lbl.minAltM * 1.25), alt);
            }
            if (lbl.maxAltM < 1500000.0) {
                lodFade *= 1.0f - smoothstepf(static_cast<float>(lbl.maxAltM * 0.75), static_cast<float>(lbl.maxAltM * 1.25), alt);
            }
            if (lodFade <= 0.01f) continue;

            float sx = 0.0f, sy = 0.0f;
            bool projected = false;
            if (useGlobeProj) {
                projected = GlobePass::projectLatLonToScreen(lbl.lat, lbl.lon, camera, gpu.width(), gpu.height(), sx, sy);
            } else if (tileTerrain && tileTerrain->isReady()) {
                const float elevM = tileTerrain->sampleElevationM(lbl.lat, lbl.lon) + static_cast<float>(lbl.elevOffsetM);
                projected = tileTerrain->projectLatLonToScreen(lbl.lat, lbl.lon, elevM, camera, gpu.width(), gpu.height(), sx, sy);
            } else if (terrain && terrain->isReady()) {
                const float elevM = terrain->sampleElevationM(lbl.lat, lbl.lon) + static_cast<float>(lbl.elevOffsetM);
                projected = terrain->projectLatLonToScreen(lbl.lat, lbl.lon, elevM, camera, gpu.width(), gpu.height(), sx, sy);
            }
            if (!projected) {
                continue;
            }

            // Edge-clip fade-out + keep clear of bottom-left subtitle shelf (STYLE.md §4)
            const float margin = 64.0f * uiScale;
            float edgeFade = smoothstepf(0.0f, margin, sx) *
                             smoothstepf(0.0f, margin, W - sx) *
                             smoothstepf(0.0f, margin, sy) *
                             smoothstepf(0.0f, margin * 2.2f, H - sy);
            const float alpha = appearFade * lodFade * edgeFade;
            if (alpha <= 0.01f) continue;

            if (lbl.pin) {
                // Amber pin core + expanding ring pulse + crisp leader tick
                const float rCore = 4.5f * uiScale;
                pushQuad(sx - rCore, sy - rCore, sx + rCore, sy + rCore,
                         0, 0, 1, 1, 1.0f, 0.765f, 0.420f, alpha, 2.0f);

                const float pulseT = std::fmod(static_cast<float>(timeSec - lbl.appearSec) * 0.65f, 1.0f);
                const float rRing = (6.0f + pulseT * 22.0f) * uiScale;
                const float ringA = alpha * (1.0f - pulseT) * 0.85f;
                pushQuad(sx - rRing, sy - rRing, sx + rRing, sy + rRing,
                         0, 0, 1, 1, 1.0f, 0.651f, 0.239f, ringA, 3.0f);

                // Vertical leader stem upward
                const float stemH = 26.0f * uiScale;
                pushSolidRect(sx - 0.75f * uiScale, sy - stemH, 1.5f * uiScale, stemH - rCore,
                              0.965f, 0.933f, 0.878f, alpha * 0.75f);

                pushText(textEngine, primaryFont_, 22.0f * uiScale, lbl.text,
                         sx + 10.0f * uiScale, sy - stemH + 4.0f * uiScale,
                         0.965f, 0.933f, 0.878f, alpha, 0.05f, false);

                if (!lbl.subtext.empty()) {
                    const FontId subFont = hasNonAscii(lbl.subtext) ? scriptFont_ : primaryFont_;
                    pushText(textEngine, subFont, 15.0f * uiScale, lbl.subtext,
                             sx + 10.0f * uiScale, sy - stemH + 22.0f * uiScale,
                             0.737f, 0.859f, 0.902f, alpha * 0.88f, 0.02f, false);
                }
            } else if (lbl.kind == "region") {
                pushText(textEngine, primaryFont_, 30.0f * uiScale, lbl.text,
                         sx, sy, 0.965f, 0.933f, 0.878f, alpha * 0.86f, 0.30f, true);
                if (!lbl.subtext.empty()) {
                    const FontId subFont = hasNonAscii(lbl.subtext) ? scriptFont_ : primaryFont_;
                    pushText(textEngine, subFont, 18.0f * uiScale, lbl.subtext,
                             sx, sy + 24.0f * uiScale, 1.0f, 0.765f, 0.420f, alpha * 0.78f, 0.04f, true);
                }
            } else if (lbl.kind == "sea") {
                pushText(textEngine, primaryFont_, 21.0f * uiScale, lbl.text,
                         sx, sy, 0.737f, 0.859f, 0.902f, alpha * 0.90f, 0.22f, true);
            } else {
                pushText(textEngine, primaryFont_, 18.0f * uiScale, lbl.text,
                         sx, sy, 0.965f, 0.933f, 0.878f, alpha * 0.92f, 0.06f, true);
            }
        }

        // 1b. Animated Route Head Beacons (leading tip of active story.travel() journeys)
        for (const auto& rt : timeline.routes) {
            if (!rt.showHeadMarker || rt.points.size() < 2) continue;
            if (timeSec < rt.revealStartSec || timeSec > rt.revealEndSec + 0.65) continue;

            const double span = std::max(0.001, rt.revealEndSec - rt.revealStartSec);
            const double u = std::clamp((timeSec - rt.revealStartSec) / span, 0.0, 1.0);
            const float fadeIn = smoothstepf(0.0f, 0.25f, static_cast<float>(timeSec - rt.revealStartSec));
            const float fadeOut = (timeSec <= rt.revealEndSec)
                                      ? 1.0f
                                      : (1.0f - smoothstepf(0.0f, 0.65f, static_cast<float>(timeSec - rt.revealEndSec)));
            const float alpha = fadeIn * fadeOut;
            if (alpha <= 0.01f) continue;

            const GeoPoint head = Timeline::samplePolyline(rt.points, u);
            float sx = 0.0f, sy = 0.0f;
            bool projected = false;
            if (useGlobeProj) {
                projected = GlobePass::projectLatLonToScreen(head.lat, head.lon, camera, gpu.width(), gpu.height(), sx, sy);
            } else if (tileTerrain && tileTerrain->isReady()) {
                const float elevM = tileTerrain->sampleElevationM(head.lat, head.lon) + 180.0f;
                projected = tileTerrain->projectLatLonToScreen(head.lat, head.lon, elevM, camera, gpu.width(), gpu.height(), sx, sy);
            } else if (terrain && terrain->isReady()) {
                const float elevM = terrain->sampleElevationM(head.lat, head.lon) + 180.0f;
                projected = terrain->projectLatLonToScreen(head.lat, head.lon, elevM, camera, gpu.width(), gpu.height(), sx, sy);
            }
            if (!projected) continue;

            const float rCore = 6.5f * uiScale;
            pushQuad(sx - rCore, sy - rCore, sx + rCore, sy + rCore,
                     0, 0, 1, 1, rt.coreColor[0], rt.coreColor[1], rt.coreColor[2], alpha, 2.0f);

            const float pulseT = std::fmod(static_cast<float>(timeSec) * 1.15f, 1.0f);
            const float rRing = (8.0f + pulseT * 28.0f) * uiScale;
            const float ringA = alpha * (1.0f - pulseT) * 0.90f;
            pushQuad(sx - rRing, sy - rRing, sx + rRing, sy + rRing,
                     0, 0, 1, 1, rt.color[0], rt.color[1], rt.color[2], ringA, 3.0f);

            if (!rt.headLabel.empty()) {
                const float lx = sx + 14.0f * uiScale;
                const float ly = sy - 10.0f * uiScale;
                const float pillW = std::max(72.0f, static_cast<float>(rt.headLabel.size()) * 11.5f + 22.0f) * uiScale;
                const float pillH = 26.0f * uiScale;
                pushSolidRect(lx, ly - 17.0f * uiScale, pillW, pillH, 0.055f, 0.085f, 0.115f, 0.84f * alpha);
                pushSolidRect(lx, ly - 17.0f * uiScale, 3.0f * uiScale, pillH, rt.color[0], rt.color[1], rt.color[2], 0.95f * alpha);
                pushText(textEngine, primaryFont_, 15.0f * uiScale, rt.headLabel,
                         lx + 10.0f * uiScale, ly + 1.0f * uiScale,
                         0.98f, 0.95f, 0.88f, alpha, 0.04f, false);
            }
        }
    }

    // 2. Bottom-left Subtitle Legend Shelf (STYLE.md §4: soft dark gradient floor + amber vertical rule)
    if (const TimelineBeat* beat = timeline.activeBeat(timeSec)) {
        const std::string& sub = beat->subtitleText;
        if (!sub.empty() && timeSec <= beat->startSec + beat->speechSec + 0.35) {
            const float shelfH = 140.0f * uiScale;
            pushGradientRect(0.0f, H - shelfH, W, shelfH, 0.04f, 0.06f, 0.08f, 0.0f, 0.78f);

            const float padX = 56.0f * uiScale;
            const float ruleW = 4.0f * uiScale;
            const float ruleH = 44.0f * uiScale;
            const float ruleY = H - 88.0f * uiScale;
            pushSolidRect(padX, ruleY, ruleW, ruleH, 1.0f, 0.651f, 0.239f, 0.95f);

            // Simple word-wrap into at most 2 clean lines
            const size_t maxChars = 76;
            std::string line1 = sub;
            std::string line2;
            if (sub.size() > maxChars) {
                size_t split = sub.rfind(' ', maxChars);
                if (split != std::string::npos && split > 20) {
                    line1 = sub.substr(0, split);
                    line2 = sub.substr(split + 1);
                }
            }

            const float textX = padX + 18.0f * uiScale;
            const float fontSize = 26.0f * uiScale;
            if (line2.empty()) {
                pushText(textEngine, scriptFont_, fontSize, line1, textX, ruleY + 31.0f * uiScale,
                         0.965f, 0.933f, 0.878f, 0.96f, 0.0f, false);
            } else {
                pushText(textEngine, scriptFont_, fontSize, line1, textX, ruleY + 18.0f * uiScale,
                         0.965f, 0.933f, 0.878f, 0.96f, 0.0f, false);
                pushText(textEngine, scriptFont_, fontSize, line2, textX, ruleY + 46.0f * uiScale,
                         0.965f, 0.933f, 0.878f, 0.96f, 0.0f, false);
            }
        }
    }

    // 3. Persistent corner attribution / source line (STYLE.md §4 & §9)
    if (!timeline.sourceLine.empty() && (!hud || !hud->showInteractiveChrome)) {
        pushText(textEngine, primaryFont_, 13.0f * uiScale, timeline.sourceLine,
                 56.0f * uiScale, H - 18.0f * uiScale,
                 0.737f, 0.859f, 0.902f, 0.55f, 0.03f, false);
    }

    // 4. Documentary Historical Year Badge (top-right — visible in both interactive and video export)
    const bool drawYearBadge = (hud ? hud->showYearBadge : timeline.showYearBadge);
    if (drawYearBadge) {
        std::string yText;
        std::string eText;
        if (hud && !hud->yearText.empty()) {
            yText = hud->yearText;
            eText = hud->eraTitle;
        } else {
            const int32_t y = timeline.evaluateHistoricalYear(timeSec);
            yText = (y < 0) ? (std::to_string(-y) + " BCE") : (std::to_string(std::max(1, y)) + " CE");
        }
        const float badgeW = 290.0f * uiScale;
        const float badgeH = (eText.empty() ? 52.0f : 72.0f) * uiScale;
        const float badgeX = W - badgeW - 32.0f * uiScale;
        const float badgeY = 26.0f * uiScale;
        const bool isPrim = (hud && hud->isPrimordial);
        pushSolidRect(badgeX, badgeY, badgeW, badgeH, 0.055f, 0.085f, 0.115f, 0.78f);
        pushSolidRect(badgeX, badgeY, 4.0f * uiScale, badgeH,
                      isPrim ? 0.36f : 1.0f,
                      isPrim ? 0.78f : 0.651f,
                      isPrim ? 0.88f : 0.239f,
                      0.95f);
        pushText(textEngine, primaryFont_, (yText.size() > 11 ? 26.0f : 32.0f) * uiScale, yText,
                 badgeX + 18.0f * uiScale, badgeY + 35.0f * uiScale,
                 0.965f, 0.933f, 0.878f, 0.98f, 0.05f, false);
        if (!eText.empty()) {
            pushText(textEngine, primaryFont_, 14.0f * uiScale, eText,
                     badgeX + 18.0f * uiScale, badgeY + 58.0f * uiScale,
                     isPrim ? 0.56f : 1.0f,
                     isPrim ? 0.86f : 0.765f,
                     isPrim ? 0.92f : 0.420f,
                     0.90f, 0.03f, false);
        }
    }

    // 4b. Timed Story Chronicle Card (visible in both scripted preview/video export and interactive tours)
    auto drawChronicleCard = [&](const std::string& title,
                                 const std::string& subtitle,
                                 const std::string& badge,
                                 const std::string& body,
                                 const std::string& footer,
                                 bool showEscHint) {
        const float cw = 360.0f * uiScale;
        const float ch = 220.0f * uiScale;
        const float cx = W - cw - 32.0f * uiScale;
        const float cy = 116.0f * uiScale;

        pushSolidRect(cx, cy, cw, ch, 0.055f, 0.085f, 0.115f, 0.88f);
        pushSolidRect(cx, cy, 4.0f * uiScale, ch, 1.0f, 0.651f, 0.239f, 0.95f);

        pushText(textEngine, primaryFont_, 24.0f * uiScale, title,
                 cx + 18.0f * uiScale, cy + 32.0f * uiScale,
                 0.965f, 0.933f, 0.878f, 0.98f, 0.04f, false);
        if (!subtitle.empty()) {
            pushText(textEngine, primaryFont_, 15.0f * uiScale, subtitle,
                     cx + 18.0f * uiScale, cy + 54.0f * uiScale,
                     0.737f, 0.859f, 0.902f, 0.90f, 0.02f, false);
        }
        if (!badge.empty()) {
            pushText(textEngine, primaryFont_, 14.0f * uiScale, badge,
                     cx + 18.0f * uiScale, cy + 78.0f * uiScale,
                     1.0f, 0.765f, 0.420f, 0.95f, 0.04f, false);
        }

        const size_t charsPerLine = 44;
        size_t pos = 0;
        for (int line = 0; line < 4 && pos < body.size(); ++line) {
            size_t len = std::min(charsPerLine, body.size() - pos);
            if (pos + len < body.size()) {
                size_t sp = body.rfind(' ', pos + len);
                if (sp != std::string::npos && sp > pos + 10) len = sp - pos;
            }
            std::string seg = body.substr(pos, len);
            pushText(textEngine, scriptFont_, 15.0f * uiScale, seg,
                     cx + 18.0f * uiScale, cy + (108.0f + line * 22.0f) * uiScale,
                     0.92f, 0.93f, 0.94f, 0.90f, 0.0f, false);
            pos += len;
            while (pos < body.size() && body[pos] == ' ') ++pos;
        }

        if (!footer.empty()) {
            const std::string foot = showEscHint ? (footer + "  (Esc to close)") : footer;
            pushText(textEngine, primaryFont_, 13.0f * uiScale, foot,
                     cx + 18.0f * uiScale, cy + ch - 14.0f * uiScale,
                     0.65f, 0.76f, 0.82f, 0.72f, 0.02f, false);
        }
    };

    const bool hudCardOverride = (hud && hud->showInteractiveChrome && hud->card.visible);
    if (!hudCardOverride) {
        if (const TimelineCard* tc = timeline.activeCard(timeSec)) {
            drawChronicleCard(tc->title, tc->subtitle, tc->badge, tc->body, tc->footer, false);
        }
    }

    // 4c. Interactive Story Pause / Tour Prompt Pill
    if (hud && !hud->storyPromptText.empty()) {
        const float pw = std::min(W - 80.0f * uiScale, 680.0f * uiScale);
        const float ph = 42.0f * uiScale;
        const float px = (W - pw) * 0.5f;
        const float py = (hud->showInteractiveChrome ? (H - 148.0f * uiScale) : (H - 72.0f * uiScale));
        pushSolidRect(px, py, pw, ph, 0.06f, 0.095f, 0.13f, 0.92f);
        pushSolidRect(px, py, pw, 2.5f * uiScale, 1.0f, 0.651f, 0.239f, 0.95f);
        pushText(textEngine, primaryFont_, 16.0f * uiScale, hud->storyPromptText,
                 W * 0.5f, py + 26.0f * uiScale,
                 0.98f, 0.95f, 0.88f, 0.98f, 0.04f, true);
    }

    // 5. Interactive Map Explorer Chrome (Timeline Scrubber, Telemetry, Chronicle Card, Ctrl+K)
    if (hud && hud->showInteractiveChrome) {
        // 5a. Top-left compact telemetry & controls pill
        if (!hud->telemetryText.empty()) {
            const float px = 28.0f * uiScale;
            const float py = 26.0f * uiScale;
            const float pw = 620.0f * uiScale;
            const float ph = 36.0f * uiScale;
            pushSolidRect(px, py, pw, ph, 0.055f, 0.085f, 0.115f, 0.72f);
            pushText(textEngine, primaryFont_, 15.0f * uiScale, hud->telemetryText,
                     px + 14.0f * uiScale, py + 23.0f * uiScale,
                     0.85f, 0.90f, 0.93f, 0.92f, 0.02f, false);
        }

        // 5b. Toast notification (e.g., keyframe copied/printed)
        if (!hud->toastText.empty()) {
            const float tw = 460.0f * uiScale;
            const float th = 34.0f * uiScale;
            const float tx = (W - tw) * 0.5f;
            const float ty = 26.0f * uiScale;
            pushSolidRect(tx, ty, tw, th, 0.12f, 0.22f, 0.24f, 0.90f);
            pushSolidRect(tx, ty, tw, 2.0f * uiScale, 1.0f, 0.651f, 0.239f, 0.95f);
            pushText(textEngine, primaryFont_, 15.0f * uiScale, hud->toastText,
                     W * 0.5f, ty + 22.0f * uiScale,
                     0.98f, 0.94f, 0.86f, 0.96f, 0.02f, true);
        }

        // 5c. Bottom Historical Timeline Bar + Era Zoom Tabs
        {
            const float barW = std::min(W - 80.0f * uiScale, 860.0f * uiScale);
            const float barH = 74.0f * uiScale;
            const float barX = (W - barW) * 0.5f;
            const float barY = H - barH - 22.0f * uiScale;
            const float trackX0 = barX + 26.0f * uiScale;
            const float trackX1 = barX + barW - 26.0f * uiScale;
            const float trackY = barY + barH - 22.0f * uiScale;
            const float tabY = barY + 8.0f * uiScale;
            const float tabH = 22.0f * uiScale;

            pushSolidRect(barX, barY, barW, barH, 0.055f, 0.085f, 0.115f, 0.82f);
            pushSolidRect(barX, barY, barW, 2.0f * uiScale, 1.0f, 0.651f, 0.239f, 0.55f);

            // Era zoom tabs
            if (!hud->eraTabLabels.empty()) {
                const float tabW = (trackX1 - trackX0) / static_cast<float>(hud->eraTabLabels.size());
                for (size_t i = 0; i < hud->eraTabLabels.size(); ++i) {
                    const float x0 = trackX0 + static_cast<float>(i) * tabW + 2.0f * uiScale;
                    const float w0 = tabW - 4.0f * uiScale;
                    const bool active = (static_cast<int>(i) == hud->eraZoomIndex);
                    pushSolidRect(x0, tabY, w0, tabH,
                                  active ? 1.0f : 0.14f,
                                  active ? 0.651f : 0.20f,
                                  active ? 0.239f : 0.26f,
                                  active ? 0.90f : 0.55f);
                    pushText(textEngine, primaryFont_, 13.0f * uiScale, hud->eraTabLabels[i],
                             x0 + w0 * 0.5f, tabY + 15.5f * uiScale,
                             active ? 0.06f : 0.82f, active ? 0.08f : 0.88f, active ? 0.10f : 0.92f,
                             0.96f, 0.05f, true);
                }
            }

            // Track rail & active fill (supports hybrid Primordial + Calendar scrubber)
            const float span = std::max(1.0f, static_cast<float>(hud->timelineMaxYear - hud->timelineMinYear));
            const float frac = (hud->timelineFraction >= 0.0f)
                                   ? std::clamp(hud->timelineFraction, 0.0f, 1.0f)
                                   : std::clamp(static_cast<float>(hud->currentYear - hud->timelineMinYear) / span, 0.0f, 1.0f);
            const float trackSpan = trackX1 - trackX0;
            const float knobX = trackX0 + trackSpan * frac;

            pushSolidRect(trackX0, trackY - 2.0f * uiScale, trackSpan, 4.0f * uiScale,
                          0.32f, 0.42f, 0.48f, 0.70f);

            // Tint undated/primordial span left of the Chronological Horizon (~3000 BCE)
            if (hud->horizonFraction > 0.01f && hud->horizonFraction < 0.99f) {
                const float hx = trackX0 + trackSpan * hud->horizonFraction;
                pushSolidRect(trackX0, trackY - 2.5f * uiScale, hx - trackX0, 5.0f * uiScale,
                              0.22f, 0.56f, 0.66f, 0.55f);
                pushSolidRect(hx - 1.5f * uiScale, trackY - 7.0f * uiScale, 3.0f * uiScale, 14.0f * uiScale,
                              0.45f, 0.82f, 0.90f, 0.92f);
            }

            // Gold chronological anchor tick at 853 BCE (Battle of Qarqar)
            if (hud->anchorFraction > 0.01f && hud->anchorFraction < 0.99f) {
                const float ax = trackX0 + trackSpan * hud->anchorFraction;
                pushSolidRect(ax - 1.5f * uiScale, trackY - 8.0f * uiScale, 3.0f * uiScale, 16.0f * uiScale,
                              1.0f, 0.82f, 0.36f, 0.95f);
            }

            pushSolidRect(trackX0, trackY - 2.0f * uiScale, knobX - trackX0, 4.0f * uiScale,
                          hud->isPrimordial ? 0.36f : 1.0f,
                          hud->isPrimordial ? 0.78f : 0.651f,
                          hud->isPrimordial ? 0.88f : 0.239f,
                          0.92f);
            // Scrubber thumb
            pushSolidRect(knobX - 6.0f * uiScale, trackY - 8.0f * uiScale, 12.0f * uiScale, 16.0f * uiScale,
                          hud->isPrimordial ? 0.56f : 1.0f,
                          hud->isPrimordial ? 0.90f : 0.765f,
                          hud->isPrimordial ? 0.96f : 0.420f,
                          0.98f);
        }

        // 5d. Right-side Click-to-Inspect Chronicle Card
        if (hud->card.visible) {
            drawChronicleCard(hud->card.title, hud->card.subtitle, hud->card.badge,
                              hud->card.body, hud->card.footer, true);
        }

        // 5e. Ctrl+K Command Palette Modal
        if (hud->palette.open) {
            const float pw = 560.0f * uiScale;
            const float rowH = 38.0f * uiScale;
            const float ph = (68.0f + static_cast<float>(hud->palette.items.size()) * 38.0f + 16.0f) * uiScale;
            const float px = (W - pw) * 0.5f;
            const float py = 110.0f * uiScale;

            pushSolidRect(px, py, pw, ph, 0.05f, 0.075f, 0.105f, 0.94f);
            pushSolidRect(px, py, pw, 3.0f * uiScale, 1.0f, 0.651f, 0.239f, 0.95f);

            const std::string prompt = hud->palette.query.empty()
                                           ? "Search cities, biblical events, journeys, or years (e.g. 586 bce)..."
                                           : (hud->palette.query + "_");
            pushText(textEngine, primaryFont_, 20.0f * uiScale, prompt,
                     px + 18.0f * uiScale, py + 38.0f * uiScale,
                     hud->palette.query.empty() ? 0.55f : 0.98f,
                     hud->palette.query.empty() ? 0.65f : 0.95f,
                     hud->palette.query.empty() ? 0.72f : 0.88f,
                     0.96f, 0.02f, false);
            pushSolidRect(px + 14.0f * uiScale, py + 54.0f * uiScale, pw - 28.0f * uiScale, 1.5f * uiScale,
                          0.30f, 0.40f, 0.48f, 0.65f);

            for (size_t i = 0; i < hud->palette.items.size(); ++i) {
                const float ry = py + 64.0f * uiScale + static_cast<float>(i) * rowH;
                const bool sel = (static_cast<int>(i) == hud->palette.selectedIndex);
                if (sel) {
                    pushSolidRect(px + 8.0f * uiScale, ry, pw - 16.0f * uiScale, rowH - 2.0f * uiScale,
                                  1.0f, 0.651f, 0.239f, 0.22f);
                    pushSolidRect(px + 8.0f * uiScale, ry, 3.0f * uiScale, rowH - 2.0f * uiScale,
                                  1.0f, 0.651f, 0.239f, 0.95f);
                }
                const auto& it = hud->palette.items[i];
                pushText(textEngine, primaryFont_, 12.0f * uiScale, it.category,
                         px + 20.0f * uiScale, ry + 23.0f * uiScale,
                         1.0f, 0.765f, 0.420f, 0.92f, 0.06f, false);
                pushText(textEngine, primaryFont_, 17.0f * uiScale, it.title,
                         px + 96.0f * uiScale, ry + 23.0f * uiScale,
                         0.96f, 0.94f, 0.90f, 0.96f, 0.02f, false);
                if (!it.subtitle.empty()) {
                    pushText(textEngine, primaryFont_, 13.0f * uiScale, it.subtitle,
                             px + 330.0f * uiScale, ry + 23.0f * uiScale,
                             0.70f, 0.82f, 0.88f, 0.80f, 0.02f, false);
                }
            }
        }
    }

    if (verts_.empty()) return;

    syncAtlasToGpu(gpu, textEngine);

    const float ubo[4] = {W, H, 0.0f, 0.0f};
    wgpuQueueWriteBuffer(gpu.queue(), uniformBuf_, 0, ubo, sizeof(ubo));

    const size_t neededBytes = verts_.size() * sizeof(Vertex2D);
    if (neededBytes > vertexBufCapacity_) {
        if (vertexBuf_) wgpuBufferRelease(vertexBuf_);
        vertexBufCapacity_ = std::max(neededBytes, size_t{65536});
        WGPUBufferDescriptor vbd{};
        vbd.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
        vbd.size = vertexBufCapacity_;
        vertexBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &vbd);
    }
    wgpuQueueWriteBuffer(gpu.queue(), vertexBuf_, 0, verts_.data(), neededBytes);

    WGPURenderPassColorAttachment colorAtt{};
    colorAtt.view = (msaaView != nullptr) ? msaaView : colorTarget;
    colorAtt.resolveTarget = (msaaView != nullptr) ? colorTarget : nullptr;
    colorAtt.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
    colorAtt.loadOp = WGPULoadOp_Load;
    colorAtt.storeOp = WGPUStoreOp_Store;

    WGPURenderPassDescriptor rpDesc{};
    rpDesc.colorAttachmentCount = 1;
    rpDesc.colorAttachments = &colorAtt;

    WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &rpDesc);
    wgpuRenderPassEncoderSetPipeline(pass, pipeline_);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, bindGroup_, 0, nullptr);
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertexBuf_, 0, neededBytes);
    wgpuRenderPassEncoderDraw(pass, static_cast<uint32_t>(verts_.size()), 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

void OverlayPass::shutdown() {
    ready_ = false;
    if (pipeline_) { wgpuRenderPipelineRelease(pipeline_); pipeline_ = nullptr; }
    if (bindGroup_) { wgpuBindGroupRelease(bindGroup_); bindGroup_ = nullptr; }
    if (bindGroupLayout_) { wgpuBindGroupLayoutRelease(bindGroupLayout_); bindGroupLayout_ = nullptr; }
    if (sampler_) { wgpuSamplerRelease(sampler_); sampler_ = nullptr; }
    if (atlasView_) { wgpuTextureViewRelease(atlasView_); atlasView_ = nullptr; }
    if (atlasTex_) { wgpuTextureRelease(atlasTex_); atlasTex_ = nullptr; }
    if (vertexBuf_) { wgpuBufferRelease(vertexBuf_); vertexBuf_ = nullptr; vertexBufCapacity_ = 0; }
    if (uniformBuf_) { wgpuBufferRelease(uniformBuf_); uniformBuf_ = nullptr; }
}

} // namespace increation
