#include "render/terrain_pass.hpp"

#include <nlohmann/json.hpp>
#include <stb_image.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

namespace increation {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEarthRadiusM = 6378137.0;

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

WGPUShaderModule createShaderModule(WGPUDevice device, const std::string& wgslCode, const char* label) {
    WGPUShaderSourceWGSL wgsl{};
    wgsl.chain.sType = WGPUSType_ShaderSourceWGSL;
    wgsl.code = makeStrView(wgslCode);

    WGPUShaderModuleDescriptor desc{};
    desc.nextInChain = &wgsl.chain;
    desc.label = makeStrViewLit(label);
    return wgpuDeviceCreateShaderModule(device, &desc);
}

// Column-major 4x4 matrix multiply: out = a * b
std::array<float, 16> matMul(const std::array<float, 16>& a, const std::array<float, 16>& b) {
    std::array<float, 16> out{};
    for (int c = 0; c < 4; ++c) {
        for (int r = 0; r < 4; ++r) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += a[k * 4 + r] * b[c * 4 + k];
            }
            out[c * 4 + r] = sum;
        }
    }
    return out;
}

Vec3f normalize3(Vec3f v) {
    const float len = std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z);
    if (len < 1e-7f) return {0.0f, 1.0f, 0.0f};
    return {v.x / len, v.y / len, v.z / len};
}

Vec3f cross3(Vec3f a, Vec3f b) {
    return {
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

float dot3(Vec3f a, Vec3f b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Right-handed lookAt (column-major)
std::array<float, 16> makeLookAt(Vec3f eye, Vec3f target, Vec3f up) {
    const Vec3f f = normalize3({target.x - eye.x, target.y - eye.y, target.z - eye.z});
    const Vec3f s = normalize3(cross3(f, up));
    const Vec3f u = cross3(s, f);

    std::array<float, 16> m{};
    m[0] = s.x;  m[4] = s.y;  m[8]  = s.z;  m[12] = -dot3(s, eye);
    m[1] = u.x;  m[5] = u.y;  m[9]  = u.z;  m[13] = -dot3(u, eye);
    m[2] = -f.x; m[6] = -f.y; m[10] = -f.z; m[14] = dot3(f, eye);
    m[3] = 0.0f; m[7] = 0.0f; m[11] = 0.0f; m[15] = 1.0f;
    return m;
}

// WebGPU perspective projection (RH, Z in [0, 1], column-major)
std::array<float, 16> makePerspectiveZO(float fovYRad, float aspect, float zNear, float zFar) {
    const float f = 1.0f / std::tan(fovYRad * 0.5f);
    std::array<float, 16> m{};
    m[0] = f / std::max(0.01f, aspect);
    m[5] = f;
    m[10] = zFar / (zNear - zFar);
    m[11] = -1.0f;
    m[14] = (zFar * zNear) / (zNear - zFar);
    return m;
}

struct BakeUniforms {
    uint32_t width;
    uint32_t height;
    float metersPerTexelX;
    float metersPerTexelY;
    float sunDirX;
    float sunDirY;
    float sunTanElev;
    float exaggeration;
};

struct TerrainUniforms {
    float viewProj[16];
    float cameraPosKm[4];
    float sunDir[4];
    float regionSizeKm[4];
    float waterDeep[4];
    float waterShallow[4];
    float clipPlane[4];
    float worldOffset[4];
    float insetCutout[4];
};

} // namespace

TerrainPass::~TerrainPass() {
    shutdown();
}

bool TerrainPass::initialize(WgpuContext& gpu,
                             const std::string& regionDir,
                             const std::string& shaderDir,
                             WGPUTextureFormat targetFormat,
                             float verticalExaggeration,
                             float sunElevationDeg,
                             float sunAzimuthDeg) {
    shutdown();

    verticalExaggeration_ = verticalExaggeration;
    sunElevationDeg_ = sunElevationDeg;
    sunAzimuthDeg_ = sunAzimuthDeg;

    const std::string metaPath = regionDir + "/region.json";
    std::ifstream ifs(metaPath);
    if (!ifs.is_open()) {
        std::cerr << "[Increation Terrain] Could not open " << metaPath << "\n";
        return false;
    }

    nlohmann::json meta;
    try {
        ifs >> meta;
    } catch (const std::exception& e) {
        std::cerr << "[Increation Terrain] Failed parsing region.json: " << e.what() << "\n";
        return false;
    }

    const auto& fine = meta.at("fine");
    bounds_.width = fine.at("width").get<uint32_t>();
    bounds_.height = fine.at("height").get<uint32_t>();
    bounds_.latMin = fine.at("lat_min").get<double>();
    bounds_.latMax = fine.at("lat_max").get<double>();
    bounds_.lonMin = fine.at("lon_min").get<double>();
    bounds_.lonMax = fine.at("lon_max").get<double>();
    bounds_.mercXMin = fine.at("merc_x_min").get<double>();
    bounds_.mercXMax = fine.at("merc_x_max").get<double>();
    bounds_.mercYMin = fine.at("merc_y_min").get<double>();
    bounds_.mercYMax = fine.at("merc_y_max").get<double>();

    // Correct Web Mercator scale by cos(midLat) for true ground kilometers
    const double midLatRad = 0.5 * (bounds_.latMin + bounds_.latMax) * (kPi / 180.0);
    const double cosLat = std::cos(midLatRad);
    bounds_.widthKm = (bounds_.mercXMax - bounds_.mercXMin) * cosLat * 0.001;
    bounds_.heightKm = (bounds_.mercYMax - bounds_.mercYMin) * cosLat * 0.001;

    // 1. Load float32 elevation grid
    const std::string heightPath = regionDir + "/" + fine.at("height_file").get<std::string>();
    const size_t cellCount = static_cast<size_t>(bounds_.width) * static_cast<size_t>(bounds_.height);
    cpuHeightsM_.assign(cellCount, 0.0f);
    {
        std::ifstream hf(heightPath, std::ios::binary);
        if (!hf.is_open()) {
            std::cerr << "[Increation Terrain] Could not open " << heightPath << "\n";
            return false;
        }
        hf.read(reinterpret_cast<char*>(cpuHeightsM_.data()), static_cast<std::streamsize>(cellCount * sizeof(float)));
    }

    // Create height & shadow storage buffers
    const uint64_t bufBytes = static_cast<uint64_t>(cellCount) * sizeof(float);
    {
        WGPUBufferDescriptor bd{};
        bd.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
        bd.size = bufBytes;
        heightBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &bd);
        wgpuQueueWriteBuffer(gpu.queue(), heightBuf_, 0, cpuHeightsM_.data(), bufBytes);

        bd.usage = WGPUBufferUsage_Storage;
        shadowBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &bd);
    }

    // 2. Load Sentinel-2 albedo PNG -> RGBA8 texture
    {
        const std::string albedoPath = regionDir + "/" + fine.at("albedo_file").get<std::string>();
        int w = 0, h = 0, ch = 0;
        stbi_uc* pixels = stbi_load(albedoPath.c_str(), &w, &h, &ch, 4);
        if (!pixels) {
            std::cerr << "[Increation Terrain] Failed loading albedo: " << albedoPath << "\n";
            return false;
        }

        WGPUTextureDescriptor td{};
        td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        td.dimension = WGPUTextureDimension_2D;
        td.size = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
        td.format = WGPUTextureFormat_RGBA8Unorm;
        td.mipLevelCount = 1;
        td.sampleCount = 1;
        albedoTex_ = wgpuDeviceCreateTexture(gpu.device(), &td);
        albedoView_ = wgpuTextureCreateView(albedoTex_, nullptr);

        WGPUTexelCopyTextureInfo dst{};
        dst.texture = albedoTex_;
        dst.aspect = WGPUTextureAspect_All;
        WGPUTexelCopyBufferLayout layout{};
        layout.bytesPerRow = static_cast<uint32_t>(w) * 4u;
        layout.rowsPerImage = static_cast<uint32_t>(h);
        WGPUExtent3D extent{static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
        wgpuQueueWriteTexture(gpu.queue(), &dst, pixels, static_cast<size_t>(w) * h * 4u, &layout, &extent);
        stbi_image_free(pixels);
    }

    // 3. Load Water Mask PNG -> R8Unorm texture
    {
        const std::string waterPath = regionDir + "/" + fine.at("water_mask_file").get<std::string>();
        int w = 0, h = 0, ch = 0;
        stbi_uc* pixels = stbi_load(waterPath.c_str(), &w, &h, &ch, 1);
        if (!pixels) {
            std::cerr << "[Increation Terrain] Failed loading water mask: " << waterPath << "\n";
            return false;
        }

        WGPUTextureDescriptor td{};
        td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
        td.dimension = WGPUTextureDimension_2D;
        td.size = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
        td.format = WGPUTextureFormat_R8Unorm;
        td.mipLevelCount = 1;
        td.sampleCount = 1;
        waterTex_ = wgpuDeviceCreateTexture(gpu.device(), &td);
        waterView_ = wgpuTextureCreateView(waterTex_, nullptr);

        WGPUTexelCopyTextureInfo dst{};
        dst.texture = waterTex_;
        dst.aspect = WGPUTextureAspect_All;
        WGPUTexelCopyBufferLayout layout{};
        layout.bytesPerRow = static_cast<uint32_t>(w);
        layout.rowsPerImage = static_cast<uint32_t>(h);
        WGPUExtent3D extent{static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
        wgpuQueueWriteTexture(gpu.queue(), &dst, pixels, static_cast<size_t>(w) * h, &layout, &extent);
        stbi_image_free(pixels);
    }

    // Linear clamp sampler
    {
        WGPUSamplerDescriptor sd{};
        sd.addressModeU = WGPUAddressMode_ClampToEdge;
        sd.addressModeV = WGPUAddressMode_ClampToEdge;
        sd.addressModeW = WGPUAddressMode_ClampToEdge;
        sd.magFilter = WGPUFilterMode_Linear;
        sd.minFilter = WGPUFilterMode_Linear;
        sd.mipmapFilter = WGPUMipmapFilterMode_Linear;
        sd.maxAnisotropy = 1;
        sampler_ = wgpuDeviceCreateSampler(gpu.device(), &sd);
    }

    // Uniform buffer
    {
        WGPUBufferDescriptor ud{};
        ud.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        ud.size = sizeof(TerrainUniforms);
        uniformBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &ud);
    }

    // 4. Run GPU soft low-sun shadow bake compute shader
    if (!bakeShadows(gpu, shaderDir + "/shadow_bake.wgsl")) {
        return false;
    }

    // 5. Build terrain render pipeline + dense grid mesh
    if (!buildTerrainPipeline(gpu, shaderDir + "/terrain.wgsl", targetFormat)) {
        return false;
    }
    if (!buildGridMesh(gpu, 384u, 384u)) {
        return false;
    }
    if (!ensureDepthTarget(gpu)) {
        return false;
    }

    ready_ = true;
    std::cout << "[Increation Terrain] Ready: " << bounds_.width << "x" << bounds_.height
              << " grid (" << bounds_.widthKm << " x " << bounds_.heightKm << " km, GPU shadows baked)\n";
    return true;
}

bool TerrainPass::bakeShadows(WgpuContext& gpu, const std::string& shadowBakeWgslPath) {
    const std::string code = readTextFile(shadowBakeWgslPath);
    if (code.empty()) {
        std::cerr << "[Increation Terrain] Missing shader: " << shadowBakeWgslPath << "\n";
        return false;
    }

    WGPUShaderModule mod = createShaderModule(gpu.device(), code, "shadow_bake");
    if (!mod) return false;

    WGPUBindGroupLayoutEntry entries[3]{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Compute;
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;

    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Compute;
    entries[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;

    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Compute;
    entries[2].buffer.type = WGPUBufferBindingType_Storage;

    WGPUBindGroupLayoutDescriptor bglDesc{};
    bglDesc.entryCount = 3;
    bglDesc.entries = entries;
    WGPUBindGroupLayout bgl = wgpuDeviceCreateBindGroupLayout(gpu.device(), &bglDesc);

    WGPUPipelineLayoutDescriptor plDesc{};
    plDesc.bindGroupLayoutCount = 1;
    plDesc.bindGroupLayouts = &bgl;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(gpu.device(), &plDesc);

    WGPUComputePipelineDescriptor cpDesc{};
    cpDesc.layout = pl;
    cpDesc.compute.module = mod;
    cpDesc.compute.entryPoint = makeStrViewLit("cs_bake_shadows");
    WGPUComputePipeline pipe = wgpuDeviceCreateComputePipeline(gpu.device(), &cpDesc);

    const float azRad = sunAzimuthDeg_ * static_cast<float>(kPi / 180.0);
    const float elRad = sunElevationDeg_ * static_cast<float>(kPi / 180.0);

    BakeUniforms bu{};
    bu.width = bounds_.width;
    bu.height = bounds_.height;
    bu.metersPerTexelX = static_cast<float>((bounds_.widthKm * 1000.0) / std::max(1u, bounds_.width - 1u));
    bu.metersPerTexelY = static_cast<float>((bounds_.heightKm * 1000.0) / std::max(1u, bounds_.height - 1u));
    // Azimuth 0 = North (-Y in image space), 90 = East (+X)
    bu.sunDirX = std::sin(azRad);
    bu.sunDirY = -std::cos(azRad);
    bu.sunTanElev = std::tan(elRad);
    bu.exaggeration = verticalExaggeration_;

    WGPUBufferDescriptor ubd{};
    ubd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
    ubd.size = sizeof(BakeUniforms);
    WGPUBuffer bakeUbo = wgpuDeviceCreateBuffer(gpu.device(), &ubd);
    wgpuQueueWriteBuffer(gpu.queue(), bakeUbo, 0, &bu, sizeof(BakeUniforms));

    const uint64_t bufBytes = static_cast<uint64_t>(bounds_.width) * bounds_.height * sizeof(float);
    WGPUBindGroupEntry bgEntries[3]{};
    bgEntries[0].binding = 0; bgEntries[0].buffer = bakeUbo; bgEntries[0].size = sizeof(BakeUniforms);
    bgEntries[1].binding = 1; bgEntries[1].buffer = heightBuf_; bgEntries[1].size = bufBytes;
    bgEntries[2].binding = 2; bgEntries[2].buffer = shadowBuf_; bgEntries[2].size = bufBytes;

    WGPUBindGroupDescriptor bgDesc{};
    bgDesc.layout = bgl;
    bgDesc.entryCount = 3;
    bgDesc.entries = bgEntries;
    WGPUBindGroup bg = wgpuDeviceCreateBindGroup(gpu.device(), &bgDesc);

    WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(gpu.device(), nullptr);
    WGPUComputePassEncoder pass = wgpuCommandEncoderBeginComputePass(enc, nullptr);
    wgpuComputePassEncoderSetPipeline(pass, pipe);
    wgpuComputePassEncoderSetBindGroup(pass, 0, bg, 0, nullptr);
    wgpuComputePassEncoderDispatchWorkgroups(pass, (bounds_.width + 7u) / 8u, (bounds_.height + 7u) / 8u, 1u);
    wgpuComputePassEncoderEnd(pass);
    wgpuComputePassEncoderRelease(pass);

    WGPUCommandBuffer cmd = wgpuCommandEncoderFinish(enc, nullptr);
    wgpuCommandEncoderRelease(enc);
    wgpuQueueSubmit(gpu.queue(), 1, &cmd);
    wgpuCommandBufferRelease(cmd);
#ifndef __EMSCRIPTEN__
    wgpuDevicePoll(gpu.device(), true, nullptr);
#endif

    wgpuBindGroupRelease(bg);
    wgpuBufferRelease(bakeUbo);
    wgpuComputePipelineRelease(pipe);
    wgpuPipelineLayoutRelease(pl);
    wgpuBindGroupLayoutRelease(bgl);
    wgpuShaderModuleRelease(mod);
    return true;
}

bool TerrainPass::buildTerrainPipeline(WgpuContext& gpu, const std::string& terrainWgslPath, WGPUTextureFormat targetFormat) {
    const std::string code = readTextFile(terrainWgslPath);
    if (code.empty()) {
        std::cerr << "[Increation Terrain] Missing shader: " << terrainWgslPath << "\n";
        return false;
    }

    WGPUShaderModule mod = createShaderModule(gpu.device(), code, "terrain");
    if (!mod) return false;

    WGPUBindGroupLayoutEntry entries[6]{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;

    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;

    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Fragment;
    entries[2].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;

    entries[3].binding = 3;
    entries[3].visibility = WGPUShaderStage_Fragment;
    entries[3].texture.sampleType = WGPUTextureSampleType_Float;
    entries[3].texture.viewDimension = WGPUTextureViewDimension_2D;

    entries[4].binding = 4;
    entries[4].visibility = WGPUShaderStage_Fragment;
    entries[4].texture.sampleType = WGPUTextureSampleType_Float;
    entries[4].texture.viewDimension = WGPUTextureViewDimension_2D;

    entries[5].binding = 5;
    entries[5].visibility = WGPUShaderStage_Fragment;
    entries[5].sampler.type = WGPUSamplerBindingType_Filtering;

    WGPUBindGroupLayoutDescriptor bglDesc{};
    bglDesc.entryCount = 6;
    bglDesc.entries = entries;
    bindGroupLayout_ = wgpuDeviceCreateBindGroupLayout(gpu.device(), &bglDesc);

    const uint64_t bufBytes = static_cast<uint64_t>(bounds_.width) * bounds_.height * sizeof(float);
    WGPUBindGroupEntry bgEntries[6]{};
    bgEntries[0].binding = 0; bgEntries[0].buffer = uniformBuf_; bgEntries[0].size = sizeof(TerrainUniforms);
    bgEntries[1].binding = 1; bgEntries[1].buffer = heightBuf_; bgEntries[1].size = bufBytes;
    bgEntries[2].binding = 2; bgEntries[2].buffer = shadowBuf_; bgEntries[2].size = bufBytes;
    bgEntries[3].binding = 3; bgEntries[3].textureView = albedoView_;
    bgEntries[4].binding = 4; bgEntries[4].textureView = waterView_;
    bgEntries[5].binding = 5; bgEntries[5].sampler = sampler_;

    WGPUBindGroupDescriptor bgDesc{};
    bgDesc.layout = bindGroupLayout_;
    bgDesc.entryCount = 6;
    bgDesc.entries = bgEntries;
    bindGroup_ = wgpuDeviceCreateBindGroup(gpu.device(), &bgDesc);

    WGPUPipelineLayoutDescriptor plDesc{};
    plDesc.bindGroupLayoutCount = 1;
    plDesc.bindGroupLayouts = &bindGroupLayout_;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(gpu.device(), &plDesc);

    WGPUVertexAttribute attr{};
    attr.format = WGPUVertexFormat_Float32x2;
    attr.offset = 0;
    attr.shaderLocation = 0;

    WGPUVertexBufferLayout vbLayout{};
    vbLayout.arrayStride = sizeof(float) * 2u;
    vbLayout.stepMode = WGPUVertexStepMode_Vertex;
    vbLayout.attributeCount = 1;
    vbLayout.attributes = &attr;

    WGPUColorTargetState colorTarget{};
    colorTarget.format = targetFormat;
    colorTarget.writeMask = WGPUColorWriteMask_All;

    WGPUFragmentState frag{};
    frag.module = mod;
    frag.entryPoint = makeStrViewLit("fs_main");
    frag.targetCount = 1;
    frag.targets = &colorTarget;

    WGPUDepthStencilState depthStencil{};
    depthStencil.format = WGPUTextureFormat_Depth32Float;
    depthStencil.depthWriteEnabled = WGPUOptionalBool_True;
    depthStencil.depthCompare = WGPUCompareFunction_Less;

    WGPURenderPipelineDescriptor rpDesc{};
    rpDesc.layout = pl;
    rpDesc.vertex.module = mod;
    rpDesc.vertex.entryPoint = makeStrViewLit("vs_main");
    rpDesc.vertex.bufferCount = 1;
    rpDesc.vertex.buffers = &vbLayout;
    rpDesc.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    rpDesc.primitive.cullMode = WGPUCullMode_None;
    rpDesc.depthStencil = &depthStencil;
    rpDesc.multisample.count = gpu.msaaSamples();
    rpDesc.multisample.mask = 0xFFFFFFFFu;
    rpDesc.fragment = &frag;

    pipeline_ = wgpuDeviceCreateRenderPipeline(gpu.device(), &rpDesc);

    wgpuPipelineLayoutRelease(pl);
    wgpuShaderModuleRelease(mod);
    return pipeline_ != nullptr;
}

bool TerrainPass::buildGridMesh(WgpuContext& gpu, uint32_t segsX, uint32_t segsZ) {
    const uint32_t vx = segsX + 1u;
    const uint32_t vz = segsZ + 1u;
    std::vector<float> verts;
    verts.reserve(static_cast<size_t>(vx) * vz * 2u);

    for (uint32_t z = 0; z < vz; ++z) {
        const float v = static_cast<float>(z) / static_cast<float>(segsZ);
        for (uint32_t x = 0; x < vx; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(segsX);
            verts.push_back(u);
            verts.push_back(v);
        }
    }

    std::vector<uint32_t> indices;
    indices.reserve(static_cast<size_t>(segsX) * segsZ * 6u);
    for (uint32_t z = 0; z < segsZ; ++z) {
        for (uint32_t x = 0; x < segsX; ++x) {
            const uint32_t i0 = z * vx + x;
            const uint32_t i1 = i0 + 1u;
            const uint32_t i2 = i0 + vx;
            const uint32_t i3 = i2 + 1u;
            indices.push_back(i0);
            indices.push_back(i2);
            indices.push_back(i1);
            indices.push_back(i1);
            indices.push_back(i2);
            indices.push_back(i3);
        }
    }
    indexCount_ = static_cast<uint32_t>(indices.size());

    WGPUBufferDescriptor vbd{};
    vbd.usage = WGPUBufferUsage_Vertex | WGPUBufferUsage_CopyDst;
    vbd.size = verts.size() * sizeof(float);
    vertexBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &vbd);
    wgpuQueueWriteBuffer(gpu.queue(), vertexBuf_, 0, verts.data(), vbd.size);

    WGPUBufferDescriptor ibd{};
    ibd.usage = WGPUBufferUsage_Index | WGPUBufferUsage_CopyDst;
    ibd.size = indices.size() * sizeof(uint32_t);
    indexBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &ibd);
    wgpuQueueWriteBuffer(gpu.queue(), indexBuf_, 0, indices.data(), ibd.size);
    return true;
}

bool TerrainPass::ensureDepthTarget(WgpuContext& gpu) {
    if (depthTex_ && depthW_ == gpu.width() && depthH_ == gpu.height()) {
        return true;
    }
    if (depthView_) { wgpuTextureViewRelease(depthView_); depthView_ = nullptr; }
    if (depthTex_) { wgpuTextureRelease(depthTex_); depthTex_ = nullptr; }

    depthW_ = gpu.width();
    depthH_ = gpu.height();

    WGPUTextureDescriptor td{};
    td.usage = WGPUTextureUsage_RenderAttachment;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {depthW_, depthH_, 1};
    td.format = WGPUTextureFormat_Depth32Float;
    td.mipLevelCount = 1;
    td.sampleCount = gpu.msaaSamples();
    depthTex_ = wgpuDeviceCreateTexture(gpu.device(), &td);
    if (!depthTex_) return false;
    depthView_ = wgpuTextureCreateView(depthTex_, nullptr);
    return depthView_ != nullptr;
}

Vec3f TerrainPass::latLonToWorldKm(double lat, double lon, double elevM) const {
    const double mx = kEarthRadiusM * (lon * kPi / 180.0);
    const double my = kEarthRadiusM * std::log(std::tan(kPi * 0.25 + (lat * kPi / 180.0) * 0.5));
    const double u = (mx - bounds_.mercXMin) / std::max(1.0, bounds_.mercXMax - bounds_.mercXMin);
    const double v = (bounds_.mercYMax - my) / std::max(1.0, bounds_.mercYMax - bounds_.mercYMin);
    return {
        static_cast<float>((u - 0.5) * bounds_.widthKm),
        static_cast<float>((elevM * verticalExaggeration_) * 0.001),
        static_cast<float>((v - 0.5) * bounds_.heightKm)
    };
}

float TerrainPass::sampleElevationM(double lat, double lon) const {
    if (cpuHeightsM_.empty() || bounds_.width < 2 || bounds_.height < 2) return 0.0f;
    const double mx = kEarthRadiusM * (lon * kPi / 180.0);
    const double my = kEarthRadiusM * std::log(std::tan(kPi * 0.25 + (lat * kPi / 180.0) * 0.5));
    const double u = std::clamp((mx - bounds_.mercXMin) / std::max(1.0, bounds_.mercXMax - bounds_.mercXMin), 0.0, 1.0);
    const double v = std::clamp((bounds_.mercYMax - my) / std::max(1.0, bounds_.mercYMax - bounds_.mercYMin), 0.0, 1.0);
    const double fx = u * static_cast<double>(bounds_.width - 1u);
    const double fy = v * static_cast<double>(bounds_.height - 1u);
    const uint32_t x0 = static_cast<uint32_t>(fx);
    const uint32_t y0 = static_cast<uint32_t>(fy);
    const uint32_t x1 = std::min(x0 + 1u, bounds_.width - 1u);
    const uint32_t y1 = std::min(y0 + 1u, bounds_.height - 1u);
    const float tx = static_cast<float>(fx - x0);
    const float ty = static_cast<float>(fy - y0);
    const float h00 = cpuHeightsM_[static_cast<size_t>(y0) * bounds_.width + x0];
    const float h10 = cpuHeightsM_[static_cast<size_t>(y0) * bounds_.width + x1];
    const float h01 = cpuHeightsM_[static_cast<size_t>(y1) * bounds_.width + x0];
    const float h11 = cpuHeightsM_[static_cast<size_t>(y1) * bounds_.width + x1];
    return (h00 * (1.0f - tx) + h10 * tx) * (1.0f - ty) + (h01 * (1.0f - tx) + h11 * tx) * ty;
}

void TerrainPass::computeCameraMatrices(const CameraState& camera,
                                        float aspect,
                                        std::array<float, 16>& outViewProj,
                                        Vec3f& outCamPosKm) const {
    const Vec3f target = latLonToWorldKm(camera.lat, camera.lon, 0.0);
    const float distKm = static_cast<float>(std::max(0.2, camera.altitudeM * 0.001));
    const float pitchRad = static_cast<float>(std::clamp(camera.pitchDeg, 8.0, 89.0) * (kPi / 180.0));
    const float yawRad = static_cast<float>(camera.yawDeg * (kPi / 180.0));

    // Pitch 90 = straight overhead; yaw 0 = camera sits South (+Z) looking North (-Z)
    const float horizKm = distKm * std::cos(pitchRad);
    const float vertKm = distKm * std::sin(pitchRad);

    outCamPosKm = {
        target.x - std::sin(yawRad) * horizKm,
        target.y + vertKm,
        target.z + std::cos(yawRad) * horizKm
    };

    const auto view = makeLookAt(outCamPosKm, target, {0.0f, 1.0f, 0.0f});
    const float zNear = std::max(0.05f, distKm * 0.002f);
    const float zFar = std::max(500.0f, distKm * 12.0f);
    const auto proj = makePerspectiveZO(static_cast<float>(camera.fovDeg * kPi / 180.0), aspect, zNear, zFar);
    outViewProj = matMul(proj, view);
}

bool TerrainPass::projectLatLonToScreen(double lat, double lon, double elevM,
                                        const CameraState& camera,
                                        uint32_t viewportW, uint32_t viewportH,
                                        float& outScreenX, float& outScreenY) const {
    if (viewportW == 0 || viewportH == 0) return false;
    std::array<float, 16> vp{};
    Vec3f camPos{};
    computeCameraMatrices(camera, static_cast<float>(viewportW) / static_cast<float>(viewportH), vp, camPos);

    const Vec3f w = latLonToWorldKm(lat, lon, elevM);
    const float cx = vp[0] * w.x + vp[4] * w.y + vp[8] * w.z + vp[12];
    const float cy = vp[1] * w.x + vp[5] * w.y + vp[9] * w.z + vp[13];
    const float cz = vp[2] * w.x + vp[6] * w.y + vp[10] * w.z + vp[14];
    const float cw = vp[3] * w.x + vp[7] * w.y + vp[11] * w.z + vp[15];
    if (cw <= 1e-5f) return false;

    const float ndcX = cx / cw;
    const float ndcY = cy / cw;
    const float ndcZ = cz / cw;
    if (ndcZ < 0.0f || ndcZ > 1.0f) return false;

    outScreenX = (ndcX * 0.5f + 0.5f) * static_cast<float>(viewportW);
    outScreenY = (0.5f - ndcY * 0.5f) * static_cast<float>(viewportH);
    return true;
}

bool TerrainPass::containsLatLon(double lat, double lon) const {
    return lat >= bounds_.latMin && lat <= bounds_.latMax &&
           lon >= bounds_.lonMin && lon <= bounds_.lonMax;
}

std::array<float, 4> TerrainPass::footprintInBaseKm(const TerrainPass& baseFrame, float marginKm) const {
    const Vec3f nw = baseFrame.latLonToWorldKm(bounds_.latMax, bounds_.lonMin, 0.0);
    const Vec3f se = baseFrame.latLonToWorldKm(bounds_.latMin, bounds_.lonMax, 0.0);
    const float minX = std::min(nw.x, se.x) + marginKm;
    const float maxX = std::max(nw.x, se.x) - marginKm;
    const float minZ = std::min(nw.z, se.z) + marginKm;
    const float maxZ = std::max(nw.z, se.z) - marginKm;
    return {minX, minZ, maxX, maxZ};
}

void TerrainPass::render(WgpuContext& gpu,
                         WGPUCommandEncoder encoder,
                         WGPUTextureView colorTarget,
                         WGPUTextureView msaaView,
                         const CameraState& camera,
                         double timeSec,
                         const std::array<float, 4>& clipPlane,
                         const std::array<float, 4>& insetCutoutKm) {
    if (!ready_ || !ensureDepthTarget(gpu)) return;

    std::array<float, 16> vp{};
    Vec3f camPos{};
    const float aspect = static_cast<float>(gpu.width()) / static_cast<float>(std::max(1u, gpu.height()));
    computeCameraMatrices(camera, aspect, vp, camPos);

    const float azRad = sunAzimuthDeg_ * static_cast<float>(kPi / 180.0);
    const float elRad = sunElevationDeg_ * static_cast<float>(kPi / 180.0);
    const float cosEl = std::cos(elRad);

    TerrainUniforms tu{};
    std::memcpy(tu.viewProj, vp.data(), sizeof(tu.viewProj));
    tu.cameraPosKm[0] = camPos.x;
    tu.cameraPosKm[1] = camPos.y;
    tu.cameraPosKm[2] = camPos.z;
    tu.cameraPosKm[3] = static_cast<float>(timeSec);

    // Sun direction in world space (+X East, +Y Up, +Z South)
    tu.sunDir[0] = std::sin(azRad) * cosEl;
    tu.sunDir[1] = std::sin(elRad);
    tu.sunDir[2] = -std::cos(azRad) * cosEl;
    tu.sunDir[3] = verticalExaggeration_;

    tu.regionSizeKm[0] = static_cast<float>(bounds_.widthKm);
    tu.regionSizeKm[1] = static_cast<float>(bounds_.heightKm);
    tu.regionSizeKm[2] = static_cast<float>(bounds_.width);
    tu.regionSizeKm[3] = static_cast<float>(bounds_.height);

    // Deep sea #0E2230 & shallows #1F5A5C (STYLE.md §3)
    tu.waterDeep[0] = 0.055f; tu.waterDeep[1] = 0.133f; tu.waterDeep[2] = 0.188f; tu.waterDeep[3] = 1.0f;
    tu.waterShallow[0] = 0.122f; tu.waterShallow[1] = 0.353f; tu.waterShallow[2] = 0.361f; tu.waterShallow[3] = 1.0f;
    tu.clipPlane[0] = clipPlane[0];
    tu.clipPlane[1] = clipPlane[1];
    tu.clipPlane[2] = clipPlane[2];
    tu.clipPlane[3] = clipPlane[3];
    tu.worldOffset[0] = 0.0f; tu.worldOffset[1] = 0.0f; tu.worldOffset[2] = 0.0f; tu.worldOffset[3] = 0.0f;
    tu.insetCutout[0] = insetCutoutKm[0];
    tu.insetCutout[1] = insetCutoutKm[1];
    tu.insetCutout[2] = insetCutoutKm[2];
    tu.insetCutout[3] = insetCutoutKm[3];

    wgpuQueueWriteBuffer(gpu.queue(), uniformBuf_, 0, &tu, sizeof(TerrainUniforms));

    WGPURenderPassColorAttachment colorAtt{};
    colorAtt.view = (msaaView != nullptr) ? msaaView : colorTarget;
    colorAtt.resolveTarget = (msaaView != nullptr) ? colorTarget : nullptr;
    colorAtt.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
    colorAtt.loadOp = WGPULoadOp_Clear;
    colorAtt.storeOp = WGPUStoreOp_Store;
    colorAtt.clearValue = {0.055, 0.133, 0.188, 1.0}; // Deep sea / dusk horizon

    WGPURenderPassDepthStencilAttachment depthAtt{};
    depthAtt.view = depthView_;
    depthAtt.depthLoadOp = WGPULoadOp_Clear;
    depthAtt.depthStoreOp = WGPUStoreOp_Store;
    depthAtt.depthClearValue = 1.0f;

    WGPURenderPassDescriptor rpDesc{};
    rpDesc.colorAttachmentCount = 1;
    rpDesc.colorAttachments = &colorAtt;
    rpDesc.depthStencilAttachment = &depthAtt;

    WGPURenderPassEncoder pass = wgpuCommandEncoderBeginRenderPass(encoder, &rpDesc);
    wgpuRenderPassEncoderSetPipeline(pass, pipeline_);
    wgpuRenderPassEncoderSetBindGroup(pass, 0, bindGroup_, 0, nullptr);
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertexBuf_, 0, WGPU_WHOLE_SIZE);
    wgpuRenderPassEncoderSetIndexBuffer(pass, indexBuf_, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
    wgpuRenderPassEncoderDrawIndexed(pass, indexCount_, 1, 0, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

void TerrainPass::renderAsInset(WgpuContext& gpu,
                                WGPUCommandEncoder encoder,
                                WGPUTextureView colorTarget,
                                WGPUTextureView msaaView,
                                WGPUTextureView sharedDepthView,
                                const TerrainPass& baseFrame,
                                const CameraState& camera,
                                double timeSec,
                                const std::array<float, 4>& clipPlane) {
    if (!ready_ || !sharedDepthView) return;

    std::array<float, 16> vp{};
    Vec3f camPos{};
    const float aspect = static_cast<float>(gpu.width()) / static_cast<float>(std::max(1u, gpu.height()));
    baseFrame.computeCameraMatrices(camera, aspect, vp, camPos);

    // Map this inset's NW and SE corners into baseFrame's km coordinate space for exact alignment
    const Vec3f nw = baseFrame.latLonToWorldKm(bounds_.latMax, bounds_.lonMin, 0.0);
    const Vec3f se = baseFrame.latLonToWorldKm(bounds_.latMin, bounds_.lonMax, 0.0);
    const float spanX = std::abs(se.x - nw.x);
    const float spanZ = std::abs(se.z - nw.z);
    const float centerX = 0.5f * (nw.x + se.x);
    const float centerZ = 0.5f * (nw.z + se.z);

    const float azRad = sunAzimuthDeg_ * static_cast<float>(kPi / 180.0);
    const float elRad = sunElevationDeg_ * static_cast<float>(kPi / 180.0);
    const float cosEl = std::cos(elRad);

    TerrainUniforms tu{};
    std::memcpy(tu.viewProj, vp.data(), sizeof(tu.viewProj));
    tu.cameraPosKm[0] = camPos.x;
    tu.cameraPosKm[1] = camPos.y;
    tu.cameraPosKm[2] = camPos.z;
    tu.cameraPosKm[3] = static_cast<float>(timeSec);

    tu.sunDir[0] = std::sin(azRad) * cosEl;
    tu.sunDir[1] = std::sin(elRad);
    tu.sunDir[2] = -std::cos(azRad) * cosEl;
    tu.sunDir[3] = verticalExaggeration_;

    tu.regionSizeKm[0] = spanX;
    tu.regionSizeKm[1] = spanZ;
    tu.regionSizeKm[2] = static_cast<float>(bounds_.width);
    tu.regionSizeKm[3] = static_cast<float>(bounds_.height);

    tu.waterDeep[0] = 0.055f; tu.waterDeep[1] = 0.133f; tu.waterDeep[2] = 0.188f; tu.waterDeep[3] = 1.0f;
    tu.waterShallow[0] = 0.122f; tu.waterShallow[1] = 0.353f; tu.waterShallow[2] = 0.361f; tu.waterShallow[3] = 1.0f;
    tu.clipPlane[0] = clipPlane[0];
    tu.clipPlane[1] = clipPlane[1];
    tu.clipPlane[2] = clipPlane[2];
    tu.clipPlane[3] = clipPlane[3];
    tu.worldOffset[0] = centerX;
    tu.worldOffset[1] = centerZ;
    tu.worldOffset[2] = 0.03f; // Tiny 30m positive bias prevents seam fighting at overlap border
    tu.worldOffset[3] = 0.0f;
    tu.insetCutout[0] = 1.0f; tu.insetCutout[1] = 1.0f; tu.insetCutout[2] = -1.0f; tu.insetCutout[3] = -1.0f;

    wgpuQueueWriteBuffer(gpu.queue(), uniformBuf_, 0, &tu, sizeof(TerrainUniforms));

    WGPURenderPassColorAttachment colorAtt{};
    colorAtt.view = (msaaView != nullptr) ? msaaView : colorTarget;
    colorAtt.resolveTarget = (msaaView != nullptr) ? colorTarget : nullptr;
    colorAtt.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
    colorAtt.loadOp = WGPULoadOp_Load;
    colorAtt.storeOp = WGPUStoreOp_Store;

    WGPURenderPassDepthStencilAttachment depthAtt{};
    depthAtt.view = sharedDepthView;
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
    wgpuRenderPassEncoderSetIndexBuffer(pass, indexBuf_, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);
    wgpuRenderPassEncoderDrawIndexed(pass, indexCount_, 1, 0, 0, 0);
    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

void TerrainPass::shutdown() {
    ready_ = false;
    if (pipeline_) { wgpuRenderPipelineRelease(pipeline_); pipeline_ = nullptr; }
    if (bindGroup_) { wgpuBindGroupRelease(bindGroup_); bindGroup_ = nullptr; }
    if (bindGroupLayout_) { wgpuBindGroupLayoutRelease(bindGroupLayout_); bindGroupLayout_ = nullptr; }
    if (depthView_) { wgpuTextureViewRelease(depthView_); depthView_ = nullptr; }
    if (depthTex_) { wgpuTextureRelease(depthTex_); depthTex_ = nullptr; }
    if (sampler_) { wgpuSamplerRelease(sampler_); sampler_ = nullptr; }
    if (waterView_) { wgpuTextureViewRelease(waterView_); waterView_ = nullptr; }
    if (waterTex_) { wgpuTextureRelease(waterTex_); waterTex_ = nullptr; }
    if (albedoView_) { wgpuTextureViewRelease(albedoView_); albedoView_ = nullptr; }
    if (albedoTex_) { wgpuTextureRelease(albedoTex_); albedoTex_ = nullptr; }
    if (indexBuf_) { wgpuBufferRelease(indexBuf_); indexBuf_ = nullptr; }
    if (vertexBuf_) { wgpuBufferRelease(vertexBuf_); vertexBuf_ = nullptr; }
    if (uniformBuf_) { wgpuBufferRelease(uniformBuf_); uniformBuf_ = nullptr; }
    if (shadowBuf_) { wgpuBufferRelease(shadowBuf_); shadowBuf_ = nullptr; }
    if (heightBuf_) { wgpuBufferRelease(heightBuf_); heightBuf_ = nullptr; }
}

} // namespace increation
