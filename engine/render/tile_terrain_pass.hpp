#pragma once

#include "core/timeline.hpp"
#include "core/wgpu_context.hpp"
#include "increation/chrono_timeline.hpp"
#include "render/terrain_pass.hpp"
#include "render/tile_fetcher.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

namespace increation {

/**
 * Worldwide streaming Web Mercator slippy-tile 3D relief renderer.
 * - Streams AWS Terrarium DEM tiles on demand via TileFetcher with persistent
 *   local disk caching (data/tile_cache/).
 * - Shades land procedurally from elevation, slope, global climate (.clim),
 *   and world-locked fractal micro-detail (zero modern satellite artifacts).
 * - Supports dynamic epoch uniforms (sea level, moisture bias, flora factor,
 *   temperature bias) for historical, paleo-climate, Flood, and Creation eras.
 */
class TileTerrainPass {
public:
    struct EpochParams {
        float seaLevelM = 0.0f;       // Global sea level offset in meters (0 = modern, -120 = Ice Age, >0 = Flood/Creation)
        float moistureBias = 0.0f;    // Global moisture shift (-0.5 .. +0.6)
        float floraFactor = 1.0f;     // Vegetation coverage multiplier (0 = barren Day 3 pre-flora, 1 = full biome)
        float tempBias = 0.0f;        // Global temperature shift (-0.3 .. +0.3)
        float lightFactor = 1.0f;     // Day 1 void -> light (0..1)
        float skyClear = 1.0f;        // Day 2 primordial vapor veil -> clear expanse (0..1)
        float landEmergence = 1.0f;   // Day 3 dry land rising from the deep (0..1)
        float celestialFactor = 1.0f; // Day 4 directional sunlight & clarity (0..1)
    };

    TileTerrainPass() = default;
    ~TileTerrainPass();

    TileTerrainPass(const TileTerrainPass&) = delete;
    TileTerrainPass& operator=(const TileTerrainPass&) = delete;

    bool initialize(WgpuContext& gpu,
                    const std::string& cacheDir,
                    const std::string& shaderDir,
                    WGPUTextureFormat targetFormat,
                    float verticalExaggeration = 3.0f,
                    float sunElevationDeg = 22.0f,
                    float sunAzimuthDeg = 245.0f,
                    const std::string& climatePath = "");

    void setEpochParams(const EpochParams& params) noexcept { epochParams_ = params; }
    const EpochParams& epochParams() const noexcept { return epochParams_; }
    void setGenesisState(const GenesisRenderState& state) noexcept;
    void setHistoricalYear(int32_t year) noexcept;

    void shutdown();

    void render(WgpuContext& gpu,
                WGPUCommandEncoder encoder,
                WGPUTextureView colorTarget,
                WGPUTextureView msaaView,
                const CameraState& camera,
                double timeSec,
                const std::array<float, 4>& clipPlane = {0.0f, 0.0f, 0.0f, 0.0f});

    // Camera-centered local world coordinates in km (+X East, +Y Up, +Z South) with 360-deg lon wrap
    Vec3f latLonToWorldKm(double lat, double lon, double elevM, const CameraState& camera) const;

    // Sample true elevation in meters from the highest-zoom cached tile covering (lat, lon)
    float sampleElevationM(double lat, double lon) const;

    void computeCameraMatrices(const CameraState& camera,
                               float aspect,
                               std::array<float, 16>& outViewProj,
                               Vec3f& outCamPosKm) const;

    bool projectLatLonToScreen(double lat, double lon, double elevM,
                               const CameraState& camera,
                               uint32_t viewportW, uint32_t viewportH,
                               float& outScreenX, float& outScreenY) const;

    bool isReady() const { return ready_; }
    WGPUTextureView depthView() const { return depthView_; }
    int activeZoom() const { return activeZoom_; }
    size_t cachedTileCount() const { return cache_.size(); }
    size_t pendingTileCount() const { return fetcher_.pendingCount(); }

private:
    struct GpuTile {
        TileKey key{};
        uint64_t lastUsedFrame = 0;
        std::vector<float> cpuHeightsM;
        std::vector<uint8_t> cpuWaterMask;
        WGPUBuffer heightBuf = nullptr;
        WGPUTexture waterTex = nullptr;
        WGPUTextureView waterView = nullptr;
        WGPUBindGroup bindGroup = nullptr;
    };

    bool ensureDepthTarget(WgpuContext& gpu);
    bool buildClimateTexture(WgpuContext& gpu, const std::string& climatePath);
    bool buildNoiseTexture(WgpuContext& gpu);
    bool buildPipeline(WgpuContext& gpu, const std::string& wgslPath, WGPUTextureFormat targetFormat);
    bool buildGridMesh(WgpuContext& gpu, uint32_t segs);
    void uploadCompletedTiles(WgpuContext& gpu);
    void evictIfNeeded();
    void releaseGpuTile(GpuTile& t);

    static constexpr int kMinZoom = 2;
    static constexpr int kMaxZoom = 11;
    static constexpr size_t kMaxCachedTiles = 192;
    static constexpr uint32_t kMaxDrawSlots = 64;
    static constexpr uint32_t kUniformStride = 256; // 256-byte aligned dynamic offset

    TileFetcher fetcher_;
    std::unordered_map<TileKey, std::unique_ptr<GpuTile>, TileKeyHash> cache_;
    uint64_t frameCounter_ = 0;
    int activeZoom_ = 5;

    float verticalExaggeration_ = 3.0f;
    float sunElevationDeg_ = 22.0f;
    float sunAzimuthDeg_ = 245.0f;
    EpochParams epochParams_{};
    bool ready_ = false;

    WGPUBuffer slotUniformBuf_ = nullptr;
    WGPUBuffer vertexBuf_ = nullptr;
    WGPUBuffer indexBuf_ = nullptr;
    uint32_t indexCount_ = 0;
    WGPUSampler sampler_ = nullptr;
    WGPUSampler climateSampler_ = nullptr;
    WGPUSampler noiseSampler_ = nullptr;
    WGPUTexture climateTex_ = nullptr;
    WGPUTextureView climateView_ = nullptr;
    WGPUTexture noiseTex_ = nullptr;
    WGPUTextureView noiseView_ = nullptr;

    WGPUTexture depthTex_ = nullptr;
    WGPUTextureView depthView_ = nullptr;
    uint32_t depthW_ = 0;
    uint32_t depthH_ = 0;

    WGPUBindGroupLayout bindGroupLayout_ = nullptr;
    WGPURenderPipeline pipeline_ = nullptr;
};

} // namespace increation
