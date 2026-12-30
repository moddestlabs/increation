#pragma once

#include "core/timeline.hpp"
#include "core/wgpu_context.hpp"
#include "render/terrain_pass.hpp"

#include <array>
#include <cstdint>
#include <string>

namespace increation {

class CrossSectionPass {
public:
    CrossSectionPass() = default;
    ~CrossSectionPass();

    CrossSectionPass(const CrossSectionPass&) = delete;
    CrossSectionPass& operator=(const CrossSectionPass&) = delete;

    bool initialize(WgpuContext& gpu,
                    const TerrainPass& terrain,
                    const CrossSectionDef& def,
                    const std::string& shaderDir,
                    WGPUTextureFormat targetFormat,
                    float verticalExaggeration = 3.0f);

    void shutdown();

    // Computes active terrain clip plane (nx, nz, d, active 0..1) for TerrainPass at timeSec
    std::array<float, 4> computeClipPlane(const TerrainPass& terrain, double timeSec) const;

    void render(WgpuContext& gpu,
                const TerrainPass& terrain,
                WGPUCommandEncoder encoder,
                WGPUTextureView colorTarget,
                WGPUTextureView msaaView,
                const CameraState& camera,
                double timeSec);

    bool isReady() const { return ready_; }

private:
    float evalCutProgress(double timeSec) const;

    CrossSectionDef def_{};
    float verticalExaggeration_ = 3.0f;
    bool ready_ = false;

    // Plane in centered XZ world space: dot(n, xz) > d is clipped
    float planeNx_ = 0.0f;
    float planeNz_ = 1.0f;
    float planeD_ = 0.0f;

    WGPUBuffer vertexBuf_ = nullptr;
    uint32_t vertexCount_ = 0;
    WGPUBuffer uniformBuf_ = nullptr;
    WGPUBindGroupLayout bindGroupLayout_ = nullptr;
    WGPUBindGroup bindGroup_ = nullptr;
    WGPURenderPipeline pipeline_ = nullptr;
};

} // namespace increation
