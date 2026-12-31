#include "render/postfx_pass.hpp"

#include <algorithm>
#include <cstring>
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

} // namespace

PostFxPass::~PostFxPass() {
    shutdown();
}

bool PostFxPass::initialize(WgpuContext& gpu, const std::string& shaderDir) {
    shutdown();

    const std::string code = readTextFile(shaderDir + "/postfx.wgsl");
    if (code.empty()) {
        std::cerr << "[Increation PostFx] Missing postfx.wgsl\n";
        return false;
    }

    WGPUShaderSourceWGSL wgsl{};
    wgsl.chain.sType = WGPUSType_ShaderSourceWGSL;
    wgsl.code = makeStrView(code);
    WGPUShaderModuleDescriptor smd{};
    smd.nextInChain = &wgsl.chain;
    smd.label = makeStrViewLit("postfx");
    WGPUShaderModule mod = wgpuDeviceCreateShaderModule(gpu.device(), &smd);
    if (!mod) return false;

    WGPUBufferDescriptor ubd{};
    ubd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    ubd.size = sizeof(float) * 8u;
    uniformBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &ubd);

    WGPUSamplerDescriptor sd{};
    sd.addressModeU = WGPUAddressMode_ClampToEdge;
    sd.addressModeV = WGPUAddressMode_ClampToEdge;
    sd.addressModeW = WGPUAddressMode_ClampToEdge;
    sd.magFilter = WGPUFilterMode_Linear;
    sd.minFilter = WGPUFilterMode_Linear;
    sd.mipmapFilter = WGPUMipmapFilterMode_Linear;
    sd.maxAnisotropy = 1;
    sampler_ = wgpuDeviceCreateSampler(gpu.device(), &sd);

    WGPUBindGroupLayoutEntry entries[3]{};
    entries[0].binding = 0; entries[0].visibility = WGPUShaderStage_Fragment; entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[1].binding = 1; entries[1].visibility = WGPUShaderStage_Fragment; entries[1].texture.sampleType = WGPUTextureSampleType_Float; entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[2].binding = 2; entries[2].visibility = WGPUShaderStage_Fragment; entries[2].sampler.type = WGPUSamplerBindingType_Filtering;

    WGPUBindGroupLayoutDescriptor bgld{};
    bgld.entryCount = 3;
    bgld.entries = entries;
    bindGroupLayout_ = wgpuDeviceCreateBindGroupLayout(gpu.device(), &bgld);

    WGPUPipelineLayoutDescriptor pld{};
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &bindGroupLayout_;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(gpu.device(), &pld);

    WGPUColorTargetState ct{};
    ct.format = gpu.colorFormat();
    ct.writeMask = WGPUColorWriteMask_All;

    WGPUFragmentState frag{};
    frag.module = mod;
    frag.entryPoint = makeStrViewLit("fs_main");
    frag.targetCount = 1;
    frag.targets = &ct;

    WGPURenderPipelineDescriptor rpd{};
    rpd.layout = pl;
    rpd.vertex.module = mod;
    rpd.vertex.entryPoint = makeStrViewLit("vs_main");
    rpd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    rpd.primitive.cullMode = WGPUCullMode_None;
    rpd.multisample.count = gpu.msaaSamples();
    rpd.multisample.mask = 0xFFFFFFFFu;
    rpd.fragment = &frag;

    pipeline_ = wgpuDeviceCreateRenderPipeline(gpu.device(), &rpd);
    wgpuPipelineLayoutRelease(pl);
    wgpuShaderModuleRelease(mod);

    if (!pipeline_ || !ensureTargets(gpu)) {
        return false;
    }

    ready_ = true;
    return true;
}

bool PostFxPass::ensureTargets(WgpuContext& gpu) {
    if (hdrResolveTex_ && targetW_ == gpu.width() && targetH_ == gpu.height()) {
        return true;
    }
    releaseTargets();

    targetW_ = std::max(1u, gpu.width());
    targetH_ = std::max(1u, gpu.height());

    if (gpu.msaaSamples() > 1) {
        WGPUTextureDescriptor td{};
        td.usage = WGPUTextureUsage_RenderAttachment;
        td.dimension = WGPUTextureDimension_2D;
        td.size = {targetW_, targetH_, 1};
        td.format = hdrFormat();
        td.mipLevelCount = 1;
        td.sampleCount = gpu.msaaSamples();
        hdrMsaaTex_ = wgpuDeviceCreateTexture(gpu.device(), &td);
        if (!hdrMsaaTex_) return false;
        hdrMsaaView_ = wgpuTextureCreateView(hdrMsaaTex_, nullptr);
    }

    {
        WGPUTextureDescriptor td{};
        td.usage = WGPUTextureUsage_RenderAttachment | WGPUTextureUsage_TextureBinding;
        td.dimension = WGPUTextureDimension_2D;
        td.size = {targetW_, targetH_, 1};
        td.format = hdrFormat();
        td.mipLevelCount = 1;
        td.sampleCount = 1;
        hdrResolveTex_ = wgpuDeviceCreateTexture(gpu.device(), &td);
        if (!hdrResolveTex_) return false;
        hdrResolveView_ = wgpuTextureCreateView(hdrResolveTex_, nullptr);
    }

    WGPUBindGroupEntry bgEntries[3]{};
    bgEntries[0].binding = 0; bgEntries[0].buffer = uniformBuf_; bgEntries[0].size = sizeof(float) * 8u;
    bgEntries[1].binding = 1; bgEntries[1].textureView = hdrResolveView_;
    bgEntries[2].binding = 2; bgEntries[2].sampler = sampler_;

    WGPUBindGroupDescriptor bgd{};
    bgd.layout = bindGroupLayout_;
    bgd.entryCount = 3;
    bgd.entries = bgEntries;
    bindGroup_ = wgpuDeviceCreateBindGroup(gpu.device(), &bgd);
    return bindGroup_ != nullptr;
}

void PostFxPass::releaseTargets() {
    if (bindGroup_) { wgpuBindGroupRelease(bindGroup_); bindGroup_ = nullptr; }
    if (hdrResolveView_) { wgpuTextureViewRelease(hdrResolveView_); hdrResolveView_ = nullptr; }
    if (hdrResolveTex_) { wgpuTextureRelease(hdrResolveTex_); hdrResolveTex_ = nullptr; }
    if (hdrMsaaView_) { wgpuTextureViewRelease(hdrMsaaView_); hdrMsaaView_ = nullptr; }
    if (hdrMsaaTex_) { wgpuTextureRelease(hdrMsaaTex_); hdrMsaaTex_ = nullptr; }
}

void PostFxPass::render(WgpuContext& gpu,
                        WGPUCommandEncoder encoder,
                        WGPUTextureView finalColorTarget,
                        WGPUTextureView finalMsaaView,
                        double timeSec,
                        float bloomStrength,
                        float tiltShiftStrength,
                        float globeBlend) {
    if (!ready_ || !ensureTargets(gpu)) return;

    const float ubo[8] = {
        1.0f / static_cast<float>(targetW_),
        1.0f / static_cast<float>(targetH_),
        static_cast<float>(timeSec),
        bloomStrength,
        tiltShiftStrength,
        0.52f,
        globeBlend,
        0.0f
    };
    wgpuQueueWriteBuffer(gpu.queue(), uniformBuf_, 0, ubo, sizeof(ubo));

    WGPURenderPassColorAttachment colorAtt{};
    colorAtt.view = (finalMsaaView != nullptr) ? finalMsaaView : finalColorTarget;
    colorAtt.resolveTarget = (finalMsaaView != nullptr) ? finalColorTarget : nullptr;
    colorAtt.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
    colorAtt.loadOp = WGPULoadOp_Clear;
    colorAtt.storeOp = WGPUStoreOp_Store;
    colorAtt.clearValue = {0.0, 0.0, 0.0, 1.0};

    WGPURenderPassDescriptor rpDesc{};
    rpDesc.colorAttachmentCount = 1;
    rpDesc.colorAttachments = &colorAtt;

    WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &rpDesc);
    wgpuRenderPassEncoderSetPipeline(pass, pipeline_);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, bindGroup_, 0, nullptr);
    wgpuRenderPassEncoderDraw(pass, 3, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

void PostFxPass::shutdown() {
    ready_ = false;
    releaseTargets();
    if (pipeline_) { wgpuRenderPipelineRelease(pipeline_); pipeline_ = nullptr; }
    if (bindGroupLayout_) { wgpuBindGroupLayoutRelease(bindGroupLayout_); bindGroupLayout_ = nullptr; }
    if (sampler_) { wgpuSamplerRelease(sampler_); sampler_ = nullptr; }
    if (uniformBuf_) { wgpuBufferRelease(uniformBuf_); uniformBuf_ = nullptr; }
}

} // namespace increation
