#pragma once

#include "core/timeline.hpp"
#include "core/wgpu_context.hpp"
#include "render/terrain_pass.hpp"
#include "render/tile_terrain_pass.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace increation {

class RibbonPass {
public:
    RibbonPass() = default;
    ~RibbonPass();

    RibbonPass(const RibbonPass&) = delete;
    RibbonPass& operator=(const RibbonPass&) = delete;

    bool initialize(WgpuContext& gpu,
                    const TerrainPass& terrain,
                    const std::vector<MapRoute>& routes,
                    const std::string& shaderDir,
                    WGPUTextureFormat targetFormat);

    // Initialize pipelines for streaming TileTerrainPass (camera-centered 360-wrap coordinates)
    bool initializeStreaming(WgpuContext& gpu,
                             const std::string& shaderDir,
                             WGPUTextureFormat targetFormat);

    // Dynamically rebuild GPU ribbon buffers (e.g., when HistoricalYear changes)
    bool setRoutes(WgpuContext& gpu,
                   const TerrainPass& terrain,
                   const std::vector<MapRoute>& routes);

    void shutdown();

    void render(WgpuContext& gpu,
                const TerrainPass& terrain,
                WGPUCommandEncoder encoder,
                WGPUTextureView colorTarget,
                WGPUTextureView msaaView,
                const CameraState& camera,
                double timeSec);

    void renderStreaming(WgpuContext& gpu,
                         const TileTerrainPass& tileTerrain,
                         const std::vector<MapRoute>& routes,
                         WGPUCommandEncoder encoder,
                         WGPUTextureView colorTarget,
                         WGPUTextureView msaaView,
                         const CameraState& camera,
                         double timeSec);

    bool isReady() const { return ready_; }

private:
    struct GpuRoute {
        MapRoute def;
        WGPUBuffer vertexBuf = nullptr;
        size_t vertexBufCapacity = 0;
        uint32_t vertexCount = 0;
        WGPUBuffer casingUniformBuf = nullptr;
        WGPUBindGroup casingBindGroup = nullptr;
        WGPUBuffer glowUniformBuf = nullptr;
        WGPUBindGroup glowBindGroup = nullptr;
    };

    bool ready_ = false;
    WGPUBindGroupLayout bindGroupLayout_ = nullptr;
    WGPURenderPipeline casingPipeline_ = nullptr;
    WGPURenderPipeline glowPipeline_ = nullptr;
    std::vector<GpuRoute> routes_;
};

} // namespace increation
