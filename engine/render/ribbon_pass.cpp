#include "render/ribbon_pass.hpp"

#include <algorithm>
#include <cmath>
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

struct RibbonVertex {
    float pos[3];
    float side[3];
    float uv[2];
};

struct RibbonUniforms {
    float viewProj[16];
    float cameraPosKm[4];
    float color[4];
    float coreColor[4];
    float params[4];
};

WGPURenderPipeline buildPipeline(WgpuContext& gpu,
                                 WGPUShaderModule mod,
                                 WGPUPipelineLayout pl,
                                 WGPUTextureFormat targetFormat,
                                 bool additive) {
    WGPUVertexAttribute attrs[3]{};
    attrs[0].format = WGPUVertexFormat_Float32x3;
    attrs[0].offset = 0;
    attrs[0].shaderLocation = 0;

    attrs[1].format = WGPUVertexFormat_Float32x3;
    attrs[1].offset = sizeof(float) * 3;
    attrs[1].shaderLocation = 1;

    attrs[2].format = WGPUVertexFormat_Float32x2;
    attrs[2].offset = sizeof(float) * 6;
    attrs[2].shaderLocation = 2;

    WGPUVertexBufferLayout vbl{};
    vbl.arrayStride = sizeof(RibbonVertex);
    vbl.stepMode = WGPUVertexStepMode_Vertex;
    vbl.attributeCount = 3;
    vbl.attributes = attrs;

    WGPUBlendState blend{};
    if (additive) {
        blend.color.operation = WGPUBlendOperation_Add;
        blend.color.srcFactor = WGPUBlendFactor_One;
        blend.color.dstFactor = WGPUBlendFactor_One;
        blend.alpha.operation = WGPUBlendOperation_Add;
        blend.alpha.srcFactor = WGPUBlendFactor_One;
        blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    } else {
        blend.color.operation = WGPUBlendOperation_Add;
        blend.color.srcFactor = WGPUBlendFactor_SrcAlpha;
        blend.color.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
        blend.alpha.operation = WGPUBlendOperation_Add;
        blend.alpha.srcFactor = WGPUBlendFactor_One;
        blend.alpha.dstFactor = WGPUBlendFactor_OneMinusSrcAlpha;
    }

    WGPUColorTargetState colorTarget{};
    colorTarget.format = targetFormat;
    colorTarget.blend = &blend;
    colorTarget.writeMask = WGPUColorWriteMask_All;

    WGPUFragmentState frag{};
    frag.module = mod;
    frag.entryPoint = makeStrViewLit("fs_main");
    frag.targetCount = 1;
    frag.targets = &colorTarget;

    WGPUDepthStencilState depthStencil{};
    depthStencil.format = WGPUTextureFormat_Depth32Float;
    depthStencil.depthWriteEnabled = WGPUOptionalBool_False;
    depthStencil.depthCompare = WGPUCompareFunction_LessEqual;

    WGPURenderPipelineDescriptor desc{};
    desc.layout = pl;
    desc.vertex.module = mod;
    desc.vertex.entryPoint = makeStrViewLit("vs_main");
    desc.vertex.bufferCount = 1;
    desc.vertex.buffers = &vbl;
    desc.primitive.topology = WGPUPrimitiveTopology_TriangleStrip;
    desc.primitive.cullMode = WGPUCullMode_None; // Double-sided per STYLE.md §9
    desc.depthStencil = &depthStencil;
    desc.multisample.count = gpu.msaaSamples();
    desc.multisample.mask = 0xFFFFFFFFu;
    desc.fragment = &frag;

    return wgpuDeviceCreateRenderPipeline(gpu.device(), &desc);
}

} // namespace

RibbonPass::~RibbonPass() {
    shutdown();
}

bool RibbonPass::initializeStreaming(WgpuContext& gpu,
                                     const std::string& shaderDir,
                                     WGPUTextureFormat targetFormat) {
    shutdown();

    const std::string code = readTextFile(shaderDir + "/ribbon.wgsl");
    if (code.empty()) {
        std::cerr << "[Increation Ribbon] Missing ribbon.wgsl\n";
        return false;
    }

    WGPUShaderSourceWGSL wgsl{};
    wgsl.chain.sType = WGPUSType_ShaderSourceWGSL;
    wgsl.code = makeStrView(code);
    WGPUShaderModuleDescriptor smd{};
    smd.nextInChain = &wgsl.chain;
    smd.label = makeStrViewLit("ribbon");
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

    WGPUPipelineLayoutDescriptor pld{};
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &bindGroupLayout_;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(gpu.device(), &pld);

    casingPipeline_ = buildPipeline(gpu, mod, pl, targetFormat, false);
    glowPipeline_ = buildPipeline(gpu, mod, pl, targetFormat, true);

    wgpuPipelineLayoutRelease(pl);
    wgpuShaderModuleRelease(mod);

    ready_ = (casingPipeline_ != nullptr && glowPipeline_ != nullptr);
    return ready_;
}

bool RibbonPass::initialize(WgpuContext& gpu,
                            const TerrainPass& terrain,
                            const std::vector<MapRoute>& routes,
                            const std::string& shaderDir,
                            WGPUTextureFormat targetFormat) {
    if (!initializeStreaming(gpu, shaderDir, targetFormat)) {
        return false;
    }
    if (!terrain.isReady()) return true;
    return setRoutes(gpu, terrain, routes);
}

bool RibbonPass::setRoutes(WgpuContext& gpu,
                           const TerrainPass& terrain,
                           const std::vector<MapRoute>& routes) {
    if (!ready_ || !terrain.isReady()) return false;

    for (auto& gr : routes_) {
        if (gr.casingBindGroup) wgpuBindGroupRelease(gr.casingBindGroup);
        if (gr.glowBindGroup) wgpuBindGroupRelease(gr.glowBindGroup);
        if (gr.casingUniformBuf) wgpuBufferRelease(gr.casingUniformBuf);
        if (gr.glowUniformBuf) wgpuBufferRelease(gr.glowUniformBuf);
        if (gr.vertexBuf) wgpuBufferRelease(gr.vertexBuf);
    }
    routes_.clear();

    for (const auto& r : routes) {
        if (r.points.size() < 2) continue;

        // Densify polyline so it hugs the real terrain heightfield smoothly
        std::vector<Vec3f> worldPts;
        constexpr int kSubdivsPerSeg = 20;
        for (size_t i = 0; i + 1 < r.points.size(); ++i) {
            const auto& a = r.points[i];
            const auto& b = r.points[i + 1];
            const int steps = (i + 2 == r.points.size()) ? kSubdivsPerSeg + 1 : kSubdivsPerSeg;
            for (int s = 0; s < steps; ++s) {
                const double t = static_cast<double>(s) / static_cast<double>(kSubdivsPerSeg);
                const double lat = a.lat + (b.lat - a.lat) * t;
                const double lon = a.lon + (b.lon - a.lon) * t;
                const float elevM = terrain.sampleElevationM(lat, lon) + 65.0f; // Lift cleanly above relief
                worldPts.push_back(terrain.latLonToWorldKm(lat, lon, elevM));
            }
        }

        // Compute cumulative arc length
        std::vector<float> arc(worldPts.size(), 0.0f);
        for (size_t i = 1; i < worldPts.size(); ++i) {
            const float dx = worldPts[i].x - worldPts[i - 1].x;
            const float dy = worldPts[i].y - worldPts[i - 1].y;
            const float dz = worldPts[i].z - worldPts[i - 1].z;
            arc[i] = arc[i - 1] + std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        const float totalArc = std::max(1e-4f, arc.back());

        std::vector<RibbonVertex> verts;
        verts.reserve(worldPts.size() * 2u);
        for (size_t i = 0; i < worldPts.size(); ++i) {
            const Vec3f& prev = worldPts[i > 0 ? i - 1 : i];
            const Vec3f& next = worldPts[i + 1 < worldPts.size() ? i + 1 : i];
            float tx = next.x - prev.x;
            float tz = next.z - prev.z;
            const float len = std::sqrt(tx * tx + tz * tz);
            if (len > 1e-6f) { tx /= len; tz /= len; }
            else { tx = 1.0f; tz = 0.0f; }

            // Horizontal perpendicular vector
            const float sx = -tz;
            const float sz = tx;
            const float sNorm = arc[i] / totalArc;

            RibbonVertex vL{{worldPts[i].x, worldPts[i].y, worldPts[i].z}, {-sx, 0.0f, -sz}, {sNorm, -1.0f}};
            RibbonVertex vR{{worldPts[i].x, worldPts[i].y, worldPts[i].z}, { sx, 0.0f,  sz}, {sNorm,  1.0f}};
            verts.push_back(vL);
            verts.push_back(vR);
        }

        GpuRoute gr;
        gr.def = r;
        gr.vertexCount = static_cast<uint32_t>(verts.size());

        WGPUBufferDescriptor vbd{};
        vbd.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
        vbd.size = verts.size() * sizeof(RibbonVertex);
        gr.vertexBuf = wgpuDeviceCreateBuffer(gpu.device(), &vbd);
        wgpuQueueWriteBuffer(gpu.queue(), gr.vertexBuf, 0, verts.data(), vbd.size);

        WGPUBufferDescriptor ubd{};
        ubd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        ubd.size = sizeof(RibbonUniforms);

        gr.casingUniformBuf = wgpuDeviceCreateBuffer(gpu.device(), &ubd);
        gr.glowUniformBuf = wgpuDeviceCreateBuffer(gpu.device(), &ubd);

        WGPUBindGroupEntry bgE{};
        bgE.binding = 0;
        bgE.size = sizeof(RibbonUniforms);
        WGPUBindGroupDescriptor bgd{};
        bgd.layout = bindGroupLayout_;
        bgd.entryCount = 1;
        bgd.entries = &bgE;

        bgE.buffer = gr.casingUniformBuf;
        gr.casingBindGroup = wgpuDeviceCreateBindGroup(gpu.device(), &bgd);
        bgE.buffer = gr.glowUniformBuf;
        gr.glowBindGroup = wgpuDeviceCreateBindGroup(gpu.device(), &bgd);

        routes_.push_back(std::move(gr));
    }

    return true;
}

void RibbonPass::render(WgpuContext& gpu,
                        const TerrainPass& terrain,
                        WGPUCommandEncoder encoder,
                        WGPUTextureView colorTarget,
                        WGPUTextureView msaaView,
                        const CameraState& camera,
                        double timeSec) {
    if (!ready_ || routes_.empty() || !terrain.depthView()) return;

    std::array<float, 16> vp{};
    Vec3f camPos{};
    const float aspect = static_cast<float>(gpu.width()) / static_cast<float>(std::max(1u, gpu.height()));
    terrain.computeCameraMatrices(camera, aspect, vp, camPos);

    for (auto& gr : routes_) {
        const double dur = std::max(0.05, gr.def.revealEndSec - gr.def.revealStartSec);
        const float reveal = static_cast<float>(std::clamp((timeSec - gr.def.revealStartSec) / dur, 0.0, 1.0));
        if (reveal <= 0.001f) continue;

        RibbonUniforms ru{};
        std::memcpy(ru.viewProj, vp.data(), sizeof(ru.viewProj));
        ru.cameraPosKm[0] = camPos.x;
        ru.cameraPosKm[1] = camPos.y;
        ru.cameraPosKm[2] = camPos.z;
        ru.cameraPosKm[3] = static_cast<float>(timeSec);
        ru.color[0] = gr.def.color[0];
        ru.color[1] = gr.def.color[1];
        ru.color[2] = gr.def.color[2];
        ru.color[3] = 1.0f;
        ru.coreColor[0] = gr.def.coreColor[0];
        ru.coreColor[1] = gr.def.coreColor[1];
        ru.coreColor[2] = gr.def.coreColor[2];
        ru.coreColor[3] = reveal;
        ru.params[0] = gr.def.widthKm * 0.5f;
        ru.params[2] = gr.def.dashed ? 1.0f : 0.0f;
        ru.params[3] = gr.def.pulseSpeed;

        if (gr.def.casing) {
            ru.params[1] = 1.0f;
            wgpuQueueWriteBuffer(gpu.queue(), gr.casingUniformBuf, 0, &ru, sizeof(RibbonUniforms));
        }
        ru.params[1] = 0.0f;
        wgpuQueueWriteBuffer(gpu.queue(), gr.glowUniformBuf, 0, &ru, sizeof(RibbonUniforms));
    }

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

    for (const auto& gr : routes_) {
        const double dur = std::max(0.05, gr.def.revealEndSec - gr.def.revealStartSec);
        const float reveal = static_cast<float>(std::clamp((timeSec - gr.def.revealStartSec) / dur, 0.0, 1.0));
        if (reveal <= 0.001f) continue;

        if (gr.def.casing) {
            wgpuRenderPassEncoderSetPipeline(pass, casingPipeline_);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, gr.casingBindGroup, 0, nullptr);
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, gr.vertexBuf, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderDraw(pass, gr.vertexCount, 1, 0, 0);
        }

        wgpuRenderPassEncoderSetPipeline(pass, glowPipeline_);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, gr.glowBindGroup, 0, nullptr);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, gr.vertexBuf, 0, WGPU_WHOLE_SIZE);
        wgpuRenderPassEncoderDraw(pass, gr.vertexCount, 1, 0, 0);
    }

    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

void RibbonPass::renderStreaming(WgpuContext& gpu,
                                 const TileTerrainPass& tileTerrain,
                                 const std::vector<MapRoute>& routes,
                                 WGPUCommandEncoder encoder,
                                 WGPUTextureView colorTarget,
                                 WGPUTextureView msaaView,
                                 const CameraState& camera,
                                 double timeSec) {
    if (!ready_ || routes.empty() || !tileTerrain.depthView()) return;

    // Ensure enough reusable GPU route slots
    while (routes_.size() < routes.size()) {
        GpuRoute gr;
        WGPUBufferDescriptor ubd{};
        ubd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        ubd.size = sizeof(RibbonUniforms);
        gr.casingUniformBuf = wgpuDeviceCreateBuffer(gpu.device(), &ubd);
        gr.glowUniformBuf = wgpuDeviceCreateBuffer(gpu.device(), &ubd);

        WGPUBindGroupEntry bgE{};
        bgE.binding = 0;
        bgE.size = sizeof(RibbonUniforms);
        WGPUBindGroupDescriptor bgd{};
        bgd.layout = bindGroupLayout_;
        bgd.entryCount = 1;
        bgd.entries = &bgE;

        bgE.buffer = gr.casingUniformBuf;
        gr.casingBindGroup = wgpuDeviceCreateBindGroup(gpu.device(), &bgd);
        bgE.buffer = gr.glowUniformBuf;
        gr.glowBindGroup = wgpuDeviceCreateBindGroup(gpu.device(), &bgd);
        routes_.push_back(std::move(gr));
    }

    std::array<float, 16> vp{};
    Vec3f camPos{};
    const float aspect = static_cast<float>(gpu.width()) / static_cast<float>(std::max(1u, gpu.height()));
    tileTerrain.computeCameraMatrices(camera, aspect, vp, camPos);

    std::vector<Vec3f> worldPts;
    std::vector<float> arc;
    std::vector<RibbonVertex> verts;

    for (size_t ri = 0; ri < routes.size(); ++ri) {
        const auto& r = routes[ri];
        auto& gr = routes_[ri];
        gr.def = r;
        gr.vertexCount = 0;
        if (r.points.size() < 2) continue;

        const double dur = std::max(0.05, r.revealEndSec - r.revealStartSec);
        const float reveal = static_cast<float>(std::clamp((timeSec - r.revealStartSec) / dur, 0.0, 1.0));
        if (reveal <= 0.001f) continue;

        worldPts.clear();
        constexpr int kSubdivs = 10;
        for (size_t i = 0; i + 1 < r.points.size(); ++i) {
            const auto& a = r.points[i];
            const auto& b = r.points[i + 1];
            const int steps = (i + 2 == r.points.size()) ? kSubdivs + 1 : kSubdivs;
            for (int s = 0; s < steps; ++s) {
                const double t = static_cast<double>(s) / static_cast<double>(kSubdivs);
                const double lat = a.lat + (b.lat - a.lat) * t;
                const double lon = a.lon + (b.lon - a.lon) * t;
                const float elevM = tileTerrain.sampleElevationM(lat, lon) + 80.0f;
                worldPts.push_back(tileTerrain.latLonToWorldKm(lat, lon, elevM, camera));
            }
        }
        if (worldPts.size() < 2) continue;

        arc.assign(worldPts.size(), 0.0f);
        for (size_t i = 1; i < worldPts.size(); ++i) {
            const float dx = worldPts[i].x - worldPts[i - 1].x;
            const float dy = worldPts[i].y - worldPts[i - 1].y;
            const float dz = worldPts[i].z - worldPts[i - 1].z;
            arc[i] = arc[i - 1] + std::sqrt(dx * dx + dy * dy + dz * dz);
        }
        const float totalArc = std::max(1e-4f, arc.back());

        verts.clear();
        verts.reserve(worldPts.size() * 2u);
        for (size_t i = 0; i < worldPts.size(); ++i) {
            const Vec3f& prev = worldPts[i > 0 ? i - 1 : i];
            const Vec3f& next = worldPts[i + 1 < worldPts.size() ? i + 1 : i];
            float tx = next.x - prev.x;
            float tz = next.z - prev.z;
            const float len = std::sqrt(tx * tx + tz * tz);
            if (len > 1e-6f) { tx /= len; tz /= len; }
            else { tx = 1.0f; tz = 0.0f; }

            const float sx = -tz;
            const float sz = tx;
            const float sNorm = arc[i] / totalArc;
            verts.push_back({{worldPts[i].x, worldPts[i].y, worldPts[i].z}, {-sx, 0.0f, -sz}, {sNorm, -1.0f}});
            verts.push_back({{worldPts[i].x, worldPts[i].y, worldPts[i].z}, { sx, 0.0f,  sz}, {sNorm,  1.0f}});
        }

        const size_t neededBytes = verts.size() * sizeof(RibbonVertex);
        if (neededBytes > gr.vertexBufCapacity) {
            if (gr.vertexBuf) wgpuBufferRelease(gr.vertexBuf);
            gr.vertexBufCapacity = std::max(neededBytes, size_t{4096});
            WGPUBufferDescriptor vbd{};
            vbd.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
            vbd.size = gr.vertexBufCapacity;
            gr.vertexBuf = wgpuDeviceCreateBuffer(gpu.device(), &vbd);
        }
        wgpuQueueWriteBuffer(gpu.queue(), gr.vertexBuf, 0, verts.data(), neededBytes);
        gr.vertexCount = static_cast<uint32_t>(verts.size());

        RibbonUniforms ru{};
        std::memcpy(ru.viewProj, vp.data(), sizeof(ru.viewProj));
        ru.cameraPosKm[0] = camPos.x;
        ru.cameraPosKm[1] = camPos.y;
        ru.cameraPosKm[2] = camPos.z;
        ru.cameraPosKm[3] = static_cast<float>(timeSec);
        ru.color[0] = r.color[0];
        ru.color[1] = r.color[1];
        ru.color[2] = r.color[2];
        ru.color[3] = 1.0f;
        ru.coreColor[0] = r.coreColor[0];
        ru.coreColor[1] = r.coreColor[1];
        ru.coreColor[2] = r.coreColor[2];
        ru.coreColor[3] = reveal;
        ru.params[0] = r.widthKm * 0.5f;
        ru.params[2] = r.dashed ? 1.0f : 0.0f;
        ru.params[3] = r.pulseSpeed;

        if (r.casing) {
            ru.params[1] = 1.0f;
            wgpuQueueWriteBuffer(gpu.queue(), gr.casingUniformBuf, 0, &ru, sizeof(RibbonUniforms));
        }
        ru.params[1] = 0.0f;
        wgpuQueueWriteBuffer(gpu.queue(), gr.glowUniformBuf, 0, &ru, sizeof(RibbonUniforms));
    }

    WGPURenderPassColorAttachment colorAtt{};
    colorAtt.view = (msaaView != nullptr) ? msaaView : colorTarget;
    colorAtt.resolveTarget = (msaaView != nullptr) ? colorTarget : nullptr;
    colorAtt.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
    colorAtt.loadOp = WGPULoadOp_Load;
    colorAtt.storeOp = WGPUStoreOp_Store;

    WGPURenderPassDepthStencilAttachment depthAtt{};
    depthAtt.view = tileTerrain.depthView();
    depthAtt.depthLoadOp = WGPULoadOp_Load;
    depthAtt.depthStoreOp = WGPUStoreOp_Store;

    WGPURenderPassDescriptor rpDesc{};
    rpDesc.colorAttachmentCount = 1;
    rpDesc.colorAttachments = &colorAtt;
    rpDesc.depthStencilAttachment = &depthAtt;

    WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &rpDesc);
    for (size_t ri = 0; ri < routes.size(); ++ri) {
        const auto& gr = routes_[ri];
        if (gr.vertexCount < 2) continue;

        if (gr.def.casing) {
            wgpuRenderPassEncoderSetPipeline(pass, casingPipeline_);
            wgpuRenderPassEncoderSetBindGroup(pass, 0, gr.casingBindGroup, 0, nullptr);
            wgpuRenderPassEncoderSetVertexBuffer(pass, 0, gr.vertexBuf, 0, WGPU_WHOLE_SIZE);
            wgpuRenderPassEncoderDraw(pass, gr.vertexCount, 1, 0, 0);
        }
        wgpuRenderPassEncoderSetPipeline(pass, glowPipeline_);
        wgpuRenderPassEncoderSetBindGroup(pass, 0, gr.glowBindGroup, 0, nullptr);
        wgpuRenderPassEncoderSetVertexBuffer(pass, 0, gr.vertexBuf, 0, WGPU_WHOLE_SIZE);
        wgpuRenderPassEncoderDraw(pass, gr.vertexCount, 1, 0, 0);
    }
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

void RibbonPass::shutdown() {
    ready_ = false;
    for (auto& gr : routes_) {
        if (gr.casingBindGroup) wgpuBindGroupRelease(gr.casingBindGroup);
        if (gr.glowBindGroup) wgpuBindGroupRelease(gr.glowBindGroup);
        if (gr.casingUniformBuf) wgpuBufferRelease(gr.casingUniformBuf);
        if (gr.glowUniformBuf) wgpuBufferRelease(gr.glowUniformBuf);
        if (gr.vertexBuf) wgpuBufferRelease(gr.vertexBuf);
    }
    routes_.clear();
    if (glowPipeline_) { wgpuRenderPipelineRelease(glowPipeline_); glowPipeline_ = nullptr; }
    if (casingPipeline_) { wgpuRenderPipelineRelease(casingPipeline_); casingPipeline_ = nullptr; }
    if (bindGroupLayout_) { wgpuBindGroupLayoutRelease(bindGroupLayout_); bindGroupLayout_ = nullptr; }
}

} // namespace increation
