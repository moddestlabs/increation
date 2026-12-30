#pragma once

#include "core/timeline.hpp"
#include "core/wgpu_context.hpp"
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
 * - Streams AWS Terrarium DEM + EOX Sentinel-2 2016 tiles on demand via TileFetcher
 *   with persistent local disk caching (data/tile_cache/).
 * - Preloads z=2 (16 tiles covering the whole Earth) and seamlessly falls back to
 *   parent-tile UV sub-quadrants while higher-LOD tiles stream in (zero holes, zero seams).
 * - Uses camera-centered local km coordinates with 360-degree east-west wrapping
 *   (zero black edges, zero float32 jitter at any zoom level anywhere on Earth).
 */
class TileTerrainPass {
public:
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
                    float sunAzimuthDeg = 245.0f);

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
        WGPUBuffer heightBuf = nullptr;
        WGPUTexture albedoTex = nullptr;
        WGPUTextureView albedoView = nullptr;
        WGPUTexture waterTex = nullptr;
        WGPUTextureView waterView = nullptr;
        WGPUBindGroup bindGroup = nullptr;
    };

    bool ensureDepthTarget(WgpuContext& gpu);
    bool buildPipeline(WgpuContext& gpu, const std::string& wgslPath, WGPUTextureFormat targetFormat);
    bool buildGridMesh(WgpuContext& gpu, uint32_t segs);
    void uploadCompletedTiles(WgpuContext& gpu);
    void evictIfNeeded();
    void releaseGpuTile(GpuTile& t);

    static constexpr int kMinZoom = 2;
    static constexpr int kMaxZoom = 11;
    static constexpr size_t kMaxCachedTiles = 96;
    static constexpr uint32_t kMaxDrawSlots = 64;
    static constexpr uint32_t kUniformStride = 256; // 256-byte aligned dynamic offset

    TileFetcher fetcher_;
    std::unordered_map<TileKey, std::unique_ptr<GpuTile>, TileKeyHash> cache_;
    uint64_t frameCounter_ = 0;
    int activeZoom_ = 5;

    float verticalExaggeration_ = 3.0f;
    float sunElevationDeg_ = 22.0f;
    float sunAzimuthDeg_ = 245.0f;
    bool ready_ = false;

    WGPUBuffer slotUniformBuf_ = nullptr;
    WGPUBuffer vertexBuf_ = nullptr;
    WGPUBuffer indexBuf_ = nullptr;
    uint32_t indexCount_ = 0;
    WGPUSampler sampler_ = nullptr;

    WGPUTexture depthTex_ = nullptr;
    WGPUTextureView depthView_ = nullptr;
    uint32_t depthW_ = 0;
    uint32_t depthH_ = 0;

    WGPUBindGroupLayout bindGroupLayout_ = nullptr;
    WGPURenderPipeline pipeline_ = nullptr;
};

} // namespace increation
