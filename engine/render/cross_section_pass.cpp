#include "render/cross_section_pass.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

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

struct CrossVertex {
    float pos[3];
    float elevM;
    float surfaceM;
    float sNorm;
};

struct CrossUniforms {
    float viewProj[16];
    float params[4];
};

} // namespace

CrossSectionPass::~CrossSectionPass() {
    shutdown();
}

bool CrossSectionPass::initialize(WgpuContext& gpu,
                                  const TerrainPass& terrain,
                                  const CrossSectionDef& def,
                                  const std::string& shaderDir,
                                  WGPUTextureFormat targetFormat,
                                  float verticalExaggeration) {
    shutdown();
    if (!def.enabled || !terrain.isReady()) return true;

    def_ = def;
    verticalExaggeration_ = verticalExaggeration;

    const std::string code = readTextFile(shaderDir + "/cross_section.wgsl");
    if (code.empty()) {
        std::cerr << "[Increation CrossSection] Missing cross_section.wgsl\n";
        return false;
    }

    const Vec3f p0 = terrain.latLonToWorldKm(def.p0.lat, def.p0.lon, 0.0);
    const Vec3f p1 = terrain.latLonToWorldKm(def.p1.lat, def.p1.lon, 0.0);
    float dx = p1.x - p0.x;
    float dz = p1.z - p0.z;
    const float len = std::max(1e-4f, std::sqrt(dx * dx + dz * dz));
    dx /= len;
    dz /= len;

    // Normal pointing Southward (+Z bias) so the camera-facing southern side sweeps away
    planeNx_ = -dz;
    planeNz_ = dx;
    if (planeNz_ < 0.0f) {
        planeNx_ = -planeNx_;
        planeNz_ = -planeNz_;
    }
    planeD_ = planeNx_ * p0.x + planeNz_ * p0.z;

    // Build dense vertical triangle strip wall along p0 -> p1
    constexpr int kCols = 160;
    std::vector<CrossVertex> verts;
    verts.reserve(static_cast<size_t>(kCols + 1) * 2u);

    for (int i = 0; i <= kCols; ++i) {
        const double t = static_cast<double>(i) / static_cast<double>(kCols);
        const double lat = def.p0.lat + (def.p1.lat - def.p0.lat) * t;
        const double lon = def.p0.lon + (def.p1.lon - def.p0.lon) * t;
        const float surfM = terrain.sampleElevationM(lat, lon);
        const float topM = std::max(surfM, def.waterLevelM) + 8.0f;

        const Vec3f topW = terrain.latLonToWorldKm(lat, lon, topM);
        const Vec3f botW = terrain.latLonToWorldKm(lat, lon, def.floorM);

        verts.push_back({{topW.x, topW.y, topW.z}, topM, surfM, static_cast<float>(t)});
        verts.push_back({{botW.x, botW.y, botW.z}, def.floorM, surfM, static_cast<float>(t)});
    }
    vertexCount_ = static_cast<uint32_t>(verts.size());

    WGPUBufferDescriptor vbd{};
    vbd.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
    vbd.size = verts.size() * sizeof(CrossVertex);
    vertexBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &vbd);
    wgpuQueueWriteBuffer(gpu.queue(), vertexBuf_, 0, verts.data(), vbd.size);

    WGPUBufferDescriptor ubd{};
    ubd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    ubd.size = sizeof(CrossUniforms);
    uniformBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &ubd);

    WGPUShaderSourceWGSL wgsl{};
    wgsl.chain.sType = WGPUSType_ShaderSourceWGSL;
    wgsl.code = makeStrView(code);
    WGPUShaderModuleDescriptor smd{};
    smd.nextInChain = &wgsl.chain;
    smd.label = makeStrViewLit("cross_section");
    WGPUShaderModule mod = wgpuDeviceCreateShaderModule(gpu.device(), &smd);
    if (!mod) return false;

    WGPUBindGroupLayoutEntry entry{};
    entry.binding = 0;
    entry.visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entry.buffer.type = WGPUBufferBindingType_Uniform;

    WGPUBindGroupLayoutDescriptor bgld{};
    bgld.entryCount = 1;
    bgld.entries = &entry;
    bindGroupLayout_ = wgpuDeviceCreateBindGroupLayout(gpu.device(), &bgld);

    WGPUBindGroupEntry bge{};
    bge.binding = 0; bge.buffer = uniformBuf_; bge.size = sizeof(CrossUniforms);
    WGPUBindGroupDescriptor bgd{};
    bgd.layout = bindGroupLayout_;
    bgd.entryCount = 1;
    bgd.entries = &bge;
    bindGroup_ = wgpuDeviceCreateBindGroup(gpu.device(), &bgd);

    WGPUPipelineLayoutDescriptor pld{};
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &bindGroupLayout_;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(gpu.device(), &pld);

    WGPUVertexAttribute attrs[4]{};
    attrs[0].format = WGPUVertexFormat_Float32x3; attrs[0].offset = 0;                 attrs[0].shaderLocation = 0;
    attrs[1].format = WGPUVertexFormat_Float32;   attrs[1].offset = sizeof(float) * 3; attrs[1].shaderLocation = 1;
    attrs[2].format = WGPUVertexFormat_Float32;   attrs[2].offset = sizeof(float) * 4; attrs[2].shaderLocation = 2;
    attrs[3].format = WGPUVertexFormat_Float32;   attrs[3].offset = sizeof(float) * 5; attrs[3].shaderLocation = 3;

    WGPUVertexBufferLayout vbl{};
    vbl.arrayStride = sizeof(CrossVertex);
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

    WGPUColorTargetState ct{};
    ct.format = targetFormat;
    ct.blend = &blend;
    ct.writeMask = WGPUColorWriteMask_All;

    WGPUFragmentState frag{};
    frag.module = mod;
    frag.entryPoint = makeStrViewLit("fs_main");
    frag.targetCount = 1;
    frag.targets = &ct;

    WGPUDepthStencilState depthStencil{};
    depthStencil.format = WGPUTextureFormat_Depth32Float;
    depthStencil.depthWriteEnabled = WGPUOptionalBool_True;
    depthStencil.depthCompare = WGPUCompareFunction_LessEqual;

    WGPURenderPipelineDescriptor rpd{};
    rpd.layout = pl;
    rpd.vertex.module = mod;
    rpd.vertex.entryPoint = makeStrViewLit("vs_main");
    rpd.vertex.bufferCount = 1;
    rpd.vertex.buffers = &vbl;
    rpd.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
    rpd.primitive.cullMode = WGPUCullMode_None;
    rpd.depthStencil = &depthStencil;
    rpd.multisample.count = gpu.msaaSamples();
    rpd.multisample.mask = 0xFFFFFFFFu;
    rpd.fragment = &frag;

    pipeline_ = wgpuDeviceCreateRenderPipeline(gpu.device(), &rpd);
    wgpuPipelineLayoutRelease(pl);
    wgpuShaderModuleRelease(mod);

    ready_ = (pipeline_ != nullptr);
    return ready_;
}

float CrossSectionPass::evalCutProgress(double timeSec) const {
    if (!def_.enabled || def_.endSec <= def_.startSec) return 0.0f;
    constexpr double kFadeSec = 1.0;
    if (timeSec < def_.startSec || timeSec > def_.endSec) return 0.0f;
    const float inT = static_cast<float>(std::clamp((timeSec - def_.startSec) / kFadeSec, 0.0, 1.0));
    const float outT = static_cast<float>(std::clamp((def_.endSec - timeSec) / kFadeSec, 0.0, 1.0));
    const float sIn = inT * inT * (3.0f - 2.0f * inT);
    const float sOut = outT * outT * (3.0f - 2.0f * outT);
    return std::min(sIn, sOut);
}

std::array<float, 4> CrossSectionPass::computeClipPlane(const TerrainPass&, double timeSec) const {
    if (!ready_) return {0.0f, 0.0f, 0.0f, 0.0f};
    const float p = evalCutProgress(timeSec);
    if (p <= 0.01f) return {0.0f, 0.0f, 0.0f, 0.0f};
    // Sweep the clip plane smoothly in from 80 km south right up to the transect line
    const float sweepOffset = (1.0f - p) * 80.0f;
    return {planeNx_, planeNz_, planeD_ + sweepOffset, p};
}

void CrossSectionPass::render(WgpuContext& gpu,
                              const TerrainPass& terrain,
                              WGPUCommandEncoder encoder,
                              WGPUTextureView colorTarget,
                              WGPUTextureView msaaView,
                              const CameraState& camera,
                              double timeSec) {
    if (!ready_ || !terrain.depthView()) return;
    const float p = evalCutProgress(timeSec);
    if (p <= 0.01f) return;

    std::array<float, 16> vp{};
    Vec3f camPos{};
    const float aspect = static_cast<float>(gpu.width()) / static_cast<float>(std::max(1u, gpu.height()));
    terrain.computeCameraMatrices(camera, aspect, vp, camPos);

    CrossUniforms cu{};
    std::memcpy(cu.viewProj, vp.data(), sizeof(cu.viewProj));
    cu.params[0] = def_.waterLevelM;
    cu.params[1] = def_.floorM;
    cu.params[2] = p;
    cu.params[3] = verticalExaggeration_;
    wgpuQueueWriteBuffer(gpu.queue(), uniformBuf_, 0, &cu, sizeof(CrossUniforms));

    WGPURenderPassColorAttachment colorAtt{};
    colorAtt.view = (msaaView != nullptr) ? msaaView : colorTarget;
    colorAtt.resolveTarget = (msaaView != nullptr) ? colorTarget : nullptr;
    colorAtt.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
    colorAtt.loadOp = WGPULoadOp_Load;
    colorAtt.storeOp = WGPUStoreOp_Store;

    WGPURenderPassDepthStencilAttachment depthAtt{};
    depthAtt.view = terrain.depthView();
    depthAtt.depthLoadOp = WGPULoadOp_Load;
    depthAtt.depthStoreOp = WGPUStoreOp_Store;

    WGPURenderPassDescriptor rpDesc{};
    rpDesc.colorAttachmentCount = 1;
    rpDesc.colorAttachments = &colorAtt;
    rpDesc.depthStencilAttachment = &depthAtt;

    WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &rpDesc);
    wgpuRenderPassEncoderSetPipeline(pass, pipeline_);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, bindGroup_, 0, nullptr);
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertexBuf_, 0, WGPU_WHOLE_SIZE);
    wgpuRenderPassEncoderDraw(pass, vertexCount_, 1, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

void CrossSectionPass::shutdown() {
    ready_ = false;
    if (pipeline_) { wgpuRenderPipelineRelease(pipeline_); pipeline_ = nullptr; }
    if (bindGroup_) { wgpuBindGroupRelease(bindGroup_); bindGroup_ = nullptr; }
    if (bindGroupLayout_) { wgpuBindGroupLayoutRelease(bindGroupLayout_); bindGroupLayout_ = nullptr; }
    if (uniformBuf_) { wgpuBufferRelease(uniformBuf_); uniformBuf_ = nullptr; }
    if (vertexBuf_) { wgpuBufferRelease(vertexBuf_); vertexBuf_ = nullptr; }
}

} // namespace increation
