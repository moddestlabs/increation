#pragma once

#include "core/timeline.hpp"
#include "core/wgpu_context.hpp"
#include "increation/chrono_timeline.hpp"

#include <string>

namespace increation {

class GlobePass {
public:
    GlobePass() = default;
    ~GlobePass();

    GlobePass(const GlobePass&) = delete;
    GlobePass& operator=(const GlobePass&) = delete;

    bool initialize(WgpuContext& gpu,
                    const std::string& shaderDir,
                    const std::string& assetDir,
                    WGPUTextureFormat targetFormat,
                    const std::string& demPath = "");

    void shutdown();

    void setGenesisState(const GenesisRenderState& state) noexcept { genesis_ = state; }
    const GenesisRenderState& genesisState() const noexcept { return genesis_; }

    void render(WgpuContext& gpu,
                WGPUCommandEncoder encoder,
                WGPUTextureView colorTarget,
                WGPUTextureView msaaView,
                const CameraState& camera,
                double beaconLat,
                double beaconLon,
                double timeSec,
                bool showBeacon = false);

    // Exact spherical projection matching globe.wgsl (with horizon back-face culling)
    static bool projectLatLonToScreen(double latDeg, double lonDeg,
                                      const CameraState& camera,
                                      uint32_t viewportW, uint32_t viewportH,
                                      float& outScreenX, float& outScreenY);

    bool isReady() const { return ready_; }

private:
    bool ready_ = false;
    GenesisRenderState genesis_{};
    WGPUBuffer uniformBuf_ = nullptr;
    WGPUTexture earthTex_ = nullptr;
    WGPUTextureView earthView_ = nullptr;
    WGPUSampler sampler_ = nullptr;
    WGPUBindGroupLayout bindGroupLayout_ = nullptr;
    WGPUBindGroup bindGroup_ = nullptr;
    WGPURenderPipeline pipeline_ = nullptr;
};

} // namespace increation
