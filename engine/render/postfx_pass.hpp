#pragma once

#include "core/wgpu_context.hpp"

#include <cstdint>
#include <string>

namespace increation {

class PostFxPass {
public:
    PostFxPass() = default;
    ~PostFxPass();

    PostFxPass(const PostFxPass&) = delete;
    PostFxPass& operator=(const PostFxPass&) = delete;

    bool initialize(WgpuContext& gpu, const std::string& shaderDir);
    void shutdown();

    bool ensureTargets(WgpuContext& gpu);

    WGPUTextureFormat hdrFormat() const { return WGPUTextureFormat_RGBA16Float; }
    WGPUTextureView hdrResolveView() const { return hdrResolveView_; }
    WGPUTextureView hdrMsaaView() const { return hdrMsaaView_; }

    void render(WgpuContext& gpu,
                WGPUCommandEncoder encoder,
                WGPUTextureView finalColorTarget,
                WGPUTextureView finalMsaaView,
                double timeSec,
                float bloomStrength = 0.65f,
                float tiltShiftStrength = 0.0f,
                float globeBlend = 0.0f);

    bool isReady() const { return ready_; }

private:
    void releaseTargets();

    bool ready_ = false;
    uint32_t targetW_ = 0;
    uint32_t targetH_ = 0;

    WGPUTexture hdrMsaaTex_ = nullptr;
    WGPUTextureView hdrMsaaView_ = nullptr;
    WGPUTexture hdrResolveTex_ = nullptr;
    WGPUTextureView hdrResolveView_ = nullptr;

    WGPUBuffer uniformBuf_ = nullptr;
    WGPUSampler sampler_ = nullptr;
    WGPUBindGroupLayout bindGroupLayout_ = nullptr;
    WGPUBindGroup bindGroup_ = nullptr;
    WGPURenderPipeline pipeline_ = nullptr;
};

} // namespace increation
