#include "render/globe_pass.hpp"
#include "increation/earth_atlas.hpp"

#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

namespace increation {

namespace {

constexpr double kPi = 3.14159265358979323846;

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

struct GlobeUniforms {
    float viewport[4];
    float camGeo[4];
    float beaconGeo[4];
    float genesisParams[4];  // x = lightFactor, y = landEmergence, z = floraFactor, w = celestialFactor
    float tectonicParams[4]; // x = tectonicProgress (0=Pangaea, 1=Modern), y = skyClear, z = seaLevelOffsetM, w = moistureBias
};

} // namespace

GlobePass::~GlobePass() {
    shutdown();
}

bool GlobePass::initialize(WgpuContext& gpu,
                           const std::string& shaderDir,
                           const std::string& assetDir,
                           WGPUTextureFormat targetFormat,
                           const std::string& demPath) {
    shutdown();

    const std::string code = readTextFile(shaderDir + "/globe.wgsl");
    if (code.empty()) {
        std::cerr << "[Increation Globe] Missing globe.wgsl\n";
        return false;
    }

    const std::string texPath = assetDir + "/earth_s2_2016.jpg";
    int w = 0, h = 0, ch = 0;
    stbi_uc* pixels = stbi_load(texPath.c_str(), &w, &h, &ch, 4);
    if (!pixels) {
        std::cerr << "[Increation Globe] Earth texture not found (" << texPath << "); globe pass disabled.\n";
        return false;
    }

    // Pack real global elevation (earth_global.dem16) into the alpha channel of earthTex_
    // Encoding: 0 = -4000m deep ocean, 64 = 0m sea level, 64..255 = 0..6000m (sqrt curve for coastal + mountain detail)
    EarthDemGrid demGrid{};
    bool hasDem = false;
    if (!demPath.empty()) {
        std::string demErr;
        hasDem = demGrid.loadFromFile(demPath, &demErr);
        if (hasDem) {
            std::cout << "[Increation Globe] Packed global elevation DEM (" << demGrid.width << "x"
                      << demGrid.height << ") into globe texture alpha for progressive Day 3 uplift.\n";
        }
    }

    for (int py = 0; py < h; ++py) {
        const double latDeg = 90.0 - (static_cast<double>(py) + 0.5) / static_cast<double>(h) * 180.0;
        for (int px = 0; px < w; ++px) {
            const size_t idx = (static_cast<size_t>(py) * static_cast<size_t>(w) + static_cast<size_t>(px)) * 4u;
            uint8_t elevByte = 64u;
            if (hasDem) {
                const double lonDeg = (static_cast<double>(px) + 0.5) / static_cast<double>(w) * 360.0 - 180.0;
                const float elevM = demGrid.sampleMeters(LatLon{latDeg, lonDeg});
                if (elevM <= 0.0f) {
                    const float tOcean = std::clamp((elevM + 4000.0f) / 4000.0f, 0.0f, 1.0f);
                    elevByte = static_cast<uint8_t>(std::lround(tOcean * 63.0f));
                } else {
                    const float tLand = std::sqrt(std::clamp(elevM / 6000.0f, 0.0f, 1.0f));
                    elevByte = static_cast<uint8_t>(std::clamp(64.0f + tLand * 191.0f, 64.0f, 255.0f));
                }
            } else {
                // Fallback when DEM file is unavailable: estimate from RGB ocean/land contrast
                const float r = static_cast<float>(pixels[idx + 0u]) / 255.0f;
                const float g = static_cast<float>(pixels[idx + 1u]) / 255.0f;
                const float b = static_cast<float>(pixels[idx + 2u]) / 255.0f;
                const float luma = 0.299f * r + 0.587f * g + 0.114f * b;
                const float blueDom = b - std::max(r, g * 0.92f);
                const bool ocean = (blueDom > 0.035f && luma < 0.32f);
                elevByte = ocean ? 20u : static_cast<uint8_t>(std::clamp(90.0f + luma * 140.0f, 70.0f, 240.0f));
            }
            pixels[idx + 3u] = elevByte;
        }
    }

    WGPUTextureDescriptor td{};
    td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    earthTex_ = wgpuDeviceCreateTexture(gpu.device(), &td);
    earthView_ = wgpuTextureCreateView(earthTex_, nullptr);

    WGPUTexelCopyTextureInfo dst{};
    dst.texture = earthTex_;
    dst.aspect = WGPUTextureAspect_All;
    WGPUTexelCopyBufferLayout layout{};
    layout.bytesPerRow = static_cast<uint32_t>(w) * 4u;
    layout.rowsPerImage = static_cast<uint32_t>(h);
    WGPUExtent3D extent{static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
    wgpuQueueWriteTexture(gpu.queue(), &dst, pixels, static_cast<size_t>(w) * h * 4u, &layout, &extent);
    stbi_image_free(pixels);

    WGPUSamplerDescriptor sd{};
    sd.addressModeU = WGPUAddressMode_Repeat;
    sd.addressModeV = WGPUAddressMode_ClampToEdge;
    sd.addressModeW = WGPUAddressMode_ClampToEdge;
    sd.magFilter = WGPUFilterMode_Linear;
    sd.minFilter = WGPUFilterMode_Linear;
    sd.mipmapFilter = WGPUMipmapFilterMode_Linear;
    sd.maxAnisotropy = 1;
    sampler_ = wgpuDeviceCreateSampler(gpu.device(), &sd);

    WGPUBufferDescriptor ubd{};
    ubd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    ubd.size = sizeof(GlobeUniforms);
    uniformBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &ubd);

    WGPUShaderSourceWGSL wgsl{};
    wgsl.chain.sType = WGPUSType_ShaderSourceWGSL;
    wgsl.code = makeStrView(code);
    WGPUShaderModuleDescriptor smd{};
    smd.nextInChain = &wgsl.chain;
    smd.label = makeStrViewLit("globe");
    WGPUShaderModule mod = wgpuDeviceCreateShaderModule(gpu.device(), &smd);
    if (!mod) return false;

    WGPUBindGroupLayoutEntry entries[3]{};
    entries[0].binding = 0; entries[0].visibility = WGPUShaderStage_Fragment; entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[1].binding = 1; entries[1].visibility = WGPUShaderStage_Fragment; entries[1].texture.sampleType = WGPUTextureSampleType_Float; entries[1].texture.viewDimension = WGPUTextureViewDimension_2D;
    entries[2].binding = 2; entries[2].visibility = WGPUShaderStage_Fragment; entries[2].sampler.type = WGPUSamplerBindingType_Filtering;

    WGPUBindGroupLayoutDescriptor bgld{};
    bgld.entryCount = 3;
    bgld.entries = entries;
    bindGroupLayout_ = wgpuDeviceCreateBindGroupLayout(gpu.device(), &bgld);

    WGPUBindGroupEntry bgEntries[3]{};
    bgEntries[0].binding = 0; bgEntries[0].buffer = uniformBuf_; bgEntries[0].size = sizeof(GlobeUniforms);
    bgEntries[1].binding = 1; bgEntries[1].textureView = earthView_;
    bgEntries[2].binding = 2; bgEntries[2].sampler = sampler_;

    WGPUBindGroupDescriptor bgd{};
    bgd.layout = bindGroupLayout_;
    bgd.entryCount = 3;
    bgd.entries = bgEntries;
    bindGroup_ = wgpuDeviceCreateBindGroup(gpu.device(), &bgd);

    WGPUPipelineLayoutDescriptor pld{};
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &bindGroupLayout_;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(gpu.device(), &pld);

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

    WGPURenderPipelineDescriptor rpd{};
    rpd.label = makeStrViewLit("globe_pipeline");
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

    ready_ = (pipeline_ != nullptr);
    return ready_;
}

void GlobePass::render(WgpuContext& gpu,
                       WGPUCommandEncoder encoder,
                       WGPUTextureView colorTarget,
                       WGPUTextureView msaaView,
                       const CameraState& camera,
                       double beaconLat,
                       double beaconLon,
                       double timeSec,
                       bool showBeacon) {
    if (!ready_ || camera.globeBlend <= 0.002) return;

    GlobeUniforms gu{};
    gu.viewport[0] = static_cast<float>(gpu.width());
    gu.viewport[1] = static_cast<float>(gpu.height());
    gu.viewport[2] = static_cast<float>(camera.fovDeg * kPi / 180.0);
    gu.viewport[3] = static_cast<float>(timeSec);

    gu.camGeo[0] = static_cast<float>(camera.lat * kPi / 180.0);
    gu.camGeo[1] = static_cast<float>(camera.lon * kPi / 180.0);
    gu.camGeo[2] = static_cast<float>(std::max(100.0, camera.altitudeM * 0.001));
    gu.camGeo[3] = static_cast<float>(std::clamp(camera.globeBlend, 0.0, 1.0));

    gu.beaconGeo[0] = static_cast<float>(beaconLat * kPi / 180.0);
    gu.beaconGeo[1] = static_cast<float>(beaconLon * kPi / 180.0);
    gu.beaconGeo[2] = static_cast<float>((beaconLon - 42.0) * kPi / 180.0); // Warm evening terminator just west of Levant
    gu.beaconGeo[3] = showBeacon ? 1.0f : 0.0f;

    gu.genesisParams[0] = genesis_.lightFactor;
    gu.genesisParams[1] = genesis_.landEmergence;
    gu.genesisParams[2] = genesis_.floraFactor;
    gu.genesisParams[3] = genesis_.celestialFactor;

    gu.tectonicParams[0] = genesis_.tectonicProgress;
    gu.tectonicParams[1] = genesis_.skyClear;
    gu.tectonicParams[2] = genesis_.seaLevelOffsetM;
    gu.tectonicParams[3] = genesis_.moistureBias;

    wgpuQueueWriteBuffer(gpu.queue(), uniformBuf_, 0, &gu, sizeof(GlobeUniforms));

    WGPURenderPassColorAttachment colorAtt{};
    colorAtt.view = (msaaView != nullptr) ? msaaView : colorTarget;
    colorAtt.resolveTarget = (msaaView != nullptr) ? colorTarget : nullptr;
    colorAtt.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
    colorAtt.loadOp = WGPULoadOp_Load;
    colorAtt.storeOp = WGPUStoreOp_Store;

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

bool GlobePass::projectLatLonToScreen(double latDeg, double lonDeg,
                                      const CameraState& camera,
                                      uint32_t viewportW, uint32_t viewportH,
                                      float& outScreenX, float& outScreenY) {
    if (viewportW == 0 || viewportH == 0) return false;

    const double aspect = static_cast<double>(viewportW) / static_cast<double>(viewportH);
    const double fovRad = camera.fovDeg * (kPi / 180.0);
    const double tanHalf = std::tan(fovRad * 0.5);

    auto geoToDir = [](double latR, double lonR, double& ox, double& oy, double& oz) {
        const double cl = std::cos(latR);
        ox = cl * std::sin(lonR);
        oy = std::sin(latR);
        oz = cl * std::cos(lonR);
    };

    const double camLatR = camera.lat * (kPi / 180.0);
    const double camLonR = camera.lon * (kPi / 180.0);
    const double altKm = std::max(100.0, camera.altitudeM * 0.001);
    const double camDist = 1.0 + std::max(0.012, altKm / 6371.0);

    double tx = 0.0, ty = 0.0, tz = 0.0;
    geoToDir(camLatR, camLonR, tx, ty, tz);
    const double cx = tx * camDist;
    const double cy = ty * camDist;
    const double cz = tz * camDist;

    // Orthonormal basis matching globe.wgsl: fwd = -target_dir, right = normalize(cross(fwd, up)), up = cross(right, fwd)
    const double fx = -tx, fy = -ty, fz = -tz;
    // cross(fwd, (0, 1, 0)) = (-fz, 0, fx)
    double rx = -fz, ry = 0.0, rz = fx;
    const double rLen = std::sqrt(rx * rx + rz * rz);
    if (rLen < 1e-8) return false;
    rx /= rLen; rz /= rLen;

    // up = cross(right, fwd)
    const double ux = ry * fz - rz * fy;
    const double uy = rz * fx - rx * fz;
    const double uz = rx * fy - ry * fx;

    double px = 0.0, py = 0.0, pz = 0.0;
    geoToDir(latDeg * (kPi / 180.0), lonDeg * (kPi / 180.0), px, py, pz);

    // Horizon visibility test on unit sphere: visible iff dot(P, camPos) > 1.0
    const double dotPC = px * cx + py * cy + pz * cz;
    if (dotPC <= 1.015) return false;

    const double vx = px - cx;
    const double vy = py - cy;
    const double vz = pz - cz;

    const double depth = vx * fx + vy * fy + vz * fz;
    if (depth <= 1e-5) return false;

    const double projR = vx * rx + vy * ry + vz * rz;
    const double projU = vx * ux + vy * uy + vz * uz;

    const double ndcX = projR / (depth * aspect * tanHalf);
    const double ndcY = projU / (depth * tanHalf);
    if (ndcX < -1.15 || ndcX > 1.15 || ndcY < -1.15 || ndcY > 1.15) return false;

    outScreenX = static_cast<float>((ndcX * 0.5 + 0.5) * static_cast<double>(viewportW));
    outScreenY = static_cast<float>((0.5 - ndcY * 0.5) * static_cast<double>(viewportH));
    return true;
}

void GlobePass::shutdown() {
    ready_ = false;
    if (pipeline_) { wgpuRenderPipelineRelease(pipeline_); pipeline_ = nullptr; }
    if (bindGroup_) { wgpuBindGroupRelease(bindGroup_); bindGroup_ = nullptr; }
    if (bindGroupLayout_) { wgpuBindGroupLayoutRelease(bindGroupLayout_); bindGroupLayout_ = nullptr; }
    if (sampler_) { wgpuSamplerRelease(sampler_); sampler_ = nullptr; }
    if (earthView_) { wgpuTextureViewRelease(earthView_); earthView_ = nullptr; }
    if (earthTex_) { wgpuTextureRelease(earthTex_); earthTex_ = nullptr; }
    if (uniformBuf_) { wgpuBufferRelease(uniformBuf_); uniformBuf_ = nullptr; }
}

} // namespace increation
