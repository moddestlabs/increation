#pragma once

#include "core/timeline.hpp"
#include "core/wgpu_context.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace increation {

struct RegionBounds {
    uint32_t width = 0;
    uint32_t height = 0;
    double latMin = 0.0;
    double latMax = 0.0;
    double lonMin = 0.0;
    double lonMax = 0.0;
    double mercXMin = 0.0;
    double mercXMax = 0.0;
    double mercYMin = 0.0;
    double mercYMax = 0.0;
    double widthKm = 1.0;
    double heightKm = 1.0;
};

struct Vec3f {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

class TerrainPass {
public:
    TerrainPass() = default;
    ~TerrainPass();

    TerrainPass(const TerrainPass&) = delete;
    TerrainPass& operator=(const TerrainPass&) = delete;

    bool initialize(WgpuContext& gpu,
                    const std::string& regionDir,
                    const std::string& shaderDir,
                    WGPUTextureFormat targetFormat,
                    float verticalExaggeration = 3.0f,
                    float sunElevationDeg = 20.0f,
                    float sunAzimuthDeg = 245.0f);

    void shutdown();

    void render(WgpuContext& gpu,
                WGPUCommandEncoder encoder,
                WGPUTextureView colorTarget,
                WGPUTextureView msaaView,
                const CameraState& camera,
                double timeSec,
                const std::array<float, 4>& clipPlane = {0.0f, 0.0f, 0.0f, 0.0f},
                const std::array<float, 4>& insetCutoutKm = {1.0f, 1.0f, -1.0f, -1.0f});

    // Render this region as a high-resolution nested inset inside baseFrame's world coordinate system
    void renderAsInset(WgpuContext& gpu,
                       WGPUCommandEncoder encoder,
                       WGPUTextureView colorTarget,
                       WGPUTextureView msaaView,
                       WGPUTextureView sharedDepthView,
                       const TerrainPass& baseFrame,
                       const CameraState& camera,
                       double timeSec,
                       const std::array<float, 4>& clipPlane = {0.0f, 0.0f, 0.0f, 0.0f});

    // Compute this region's footprint [minX, minZ, maxX, maxZ] in baseFrame's world km space (inset by marginKm)
    std::array<float, 4> footprintInBaseKm(const TerrainPass& baseFrame, float marginKm = 1.5f) const;

    bool containsLatLon(double lat, double lon) const;

    // Convert geographic (lat, lon, elevM) into centered local world coordinates in km (+X East, +Y Up, +Z South)
    Vec3f latLonToWorldKm(double lat, double lon, double elevM) const;

    // Sample true elevation in meters at (lat, lon) from the loaded CPU heightfield
    float sampleElevationM(double lat, double lon) const;

    // Compute camera ViewProj matrix and camera world position in km (shared with RibbonPass)
    void computeCameraMatrices(const CameraState& camera,
                               float aspect,
                               std::array<float, 16>& outViewProj,
                               Vec3f& outCamPosKm) const;

    // Single world -> screen projection function (STYLE.md §2) for HarfBuzz labels & pins
    bool projectLatLonToScreen(double lat, double lon, double elevM,
                               const CameraState& camera,
                               uint32_t viewportW, uint32_t viewportH,
                               float& outScreenX, float& outScreenY) const;

    bool isReady() const { return ready_; }
    const RegionBounds& bounds() const { return bounds_; }
    WGPUTextureView depthView() const { return depthView_; }

private:
    bool ensureDepthTarget(WgpuContext& gpu);
    bool bakeShadows(WgpuContext& gpu, const std::string& shadowBakeWgslPath);
    bool buildTerrainPipeline(WgpuContext& gpu, const std::string& terrainWgslPath, WGPUTextureFormat targetFormat);
    bool buildGridMesh(WgpuContext& gpu, uint32_t segsX, uint32_t segsZ);

    RegionBounds bounds_{};
    std::vector<float> cpuHeightsM_;
    float verticalExaggeration_ = 3.0f;
    float sunElevationDeg_ = 20.0f;
    float sunAzimuthDeg_ = 245.0f;
    bool ready_ = false;

    // GPU resources
    WGPUBuffer heightBuf_ = nullptr;
    WGPUBuffer shadowBuf_ = nullptr;
    WGPUBuffer uniformBuf_ = nullptr;
    WGPUBuffer vertexBuf_ = nullptr;
    WGPUBuffer indexBuf_ = nullptr;
    uint32_t indexCount_ = 0;

    WGPUTexture albedoTex_ = nullptr;
    WGPUTextureView albedoView_ = nullptr;
    WGPUTexture waterTex_ = nullptr;
    WGPUTextureView waterView_ = nullptr;
    WGPUSampler sampler_ = nullptr;

    WGPUTexture depthTex_ = nullptr;
    WGPUTextureView depthView_ = nullptr;
    uint32_t depthW_ = 0;
    uint32_t depthH_ = 0;

    WGPUBindGroupLayout bindGroupLayout_ = nullptr;
    WGPUBindGroup bindGroup_ = nullptr;
    WGPURenderPipeline pipeline_ = nullptr;
};

} // namespace increation
