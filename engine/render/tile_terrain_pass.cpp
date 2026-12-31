#include "render/tile_terrain_pass.hpp"
#include "increation/earth_atlas.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <sstream>

namespace increation {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kEarthRadiusM = 6378137.0;
constexpr double kHalfWorldM = kPi * kEarthRadiusM;
constexpr double kWorldM = 2.0 * kHalfWorldM;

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
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

float dot3(Vec3f a, Vec3f b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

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

void latLonToMercator(double latDeg, double lonDeg, double& mx, double& my) {
    const double latClamped = std::clamp(latDeg, -85.0511, 85.0511);
    mx = kEarthRadiusM * (lonDeg * kPi / 180.0);
    my = kEarthRadiusM * std::log(std::tan(kPi * 0.25 + (latClamped * kPi / 180.0) * 0.5));
}

double wrapDeltaMercX(double dmx) {
    while (dmx > kHalfWorldM) dmx -= kWorldM;
    while (dmx < -kHalfWorldM) dmx += kWorldM;
    return dmx;
}

struct TileUniforms {
    float viewProj[16];
    float cameraPosKm[4];
    float sunDir[4];
    float tileRectKm[4];
    float uvSubrect[4];
    float waterDeep[4];
    float waterShallow[4];
    float clipPlane[4];
    float geoBounds[4];     // x = lonMinDeg, y = lonMaxDeg, z = latMaxDeg, w = latMinDeg
    float epochParams[4];   // x = seaLevelM, y = moistureBias, z = floraFactor, w = tempBias
    float genesisParams[4]; // x = lightFactor, y = skyClear, z = landEmergence, w = celestialFactor
};
static_assert(sizeof(TileUniforms) <= 256, "TileUniforms must fit in 256-byte dynamic stride");

} // namespace

TileTerrainPass::~TileTerrainPass() {
    shutdown();
}

bool TileTerrainPass::initialize(WgpuContext& gpu,
                                 const std::string& cacheDir,
                                 const std::string& shaderDir,
                                 WGPUTextureFormat targetFormat,
                                 float verticalExaggeration,
                                 float sunElevationDeg,
                                 float sunAzimuthDeg,
                                 const std::string& climatePath) {
    shutdown();

    verticalExaggeration_ = verticalExaggeration;
    sunElevationDeg_ = sunElevationDeg;
    sunAzimuthDeg_ = sunAzimuthDeg;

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

    {
        WGPUSamplerDescriptor csd{};
        csd.addressModeU = WGPUAddressMode_Repeat;
        csd.addressModeV = WGPUAddressMode_ClampToEdge;
        csd.addressModeW = WGPUAddressMode_ClampToEdge;
        csd.magFilter = WGPUFilterMode_Linear;
        csd.minFilter = WGPUFilterMode_Linear;
        csd.mipmapFilter = WGPUMipmapFilterMode_Linear;
        csd.maxAnisotropy = 1;
        climateSampler_ = wgpuDeviceCreateSampler(gpu.device(), &csd);
    }

    {
        WGPUSamplerDescriptor nsd{};
        nsd.addressModeU = WGPUAddressMode_Repeat;
        nsd.addressModeV = WGPUAddressMode_Repeat;
        nsd.addressModeW = WGPUAddressMode_ClampToEdge;
        nsd.magFilter = WGPUFilterMode_Linear;
        nsd.minFilter = WGPUFilterMode_Linear;
        nsd.mipmapFilter = WGPUMipmapFilterMode_Linear;
        nsd.maxAnisotropy = 1;
        noiseSampler_ = wgpuDeviceCreateSampler(gpu.device(), &nsd);
    }

    if (!buildClimateTexture(gpu, climatePath)) {
        return false;
    }
    if (!buildNoiseTexture(gpu)) {
        return false;
    }

    {
        WGPUBufferDescriptor ubd{};
        ubd.usage = WGPUBufferUsage_Uniform | WGPUBufferUsage_CopyDst;
        ubd.size = static_cast<uint64_t>(kMaxDrawSlots) * kUniformStride;
        slotUniformBuf_ = wgpuDeviceCreateBuffer(gpu.device(), &ubd);
    }

    if (!buildPipeline(gpu, shaderDir + "/tile_terrain.wgsl", targetFormat)) {
        return false;
    }
#ifdef __EMSCRIPTEN__
    constexpr uint32_t kGridSegs = 32u;
#else
    constexpr uint32_t kGridSegs = 64u;
#endif
    if (!buildGridMesh(gpu, kGridSegs)) {
        return false;
    }
    if (!ensureDepthTarget(gpu)) {
        return false;
    }

    fetcher_.start(cacheDir, 4);

    // Preload all 16 z=2 base tiles so the entire planet is covered within ~1s
    for (int y = 0; y < 4; ++y) {
        for (int x = 0; x < 4; ++x) {
            fetcher_.requestTile({kMinZoom, x, y}, true);
        }
    }

    ready_ = true;
    std::cout << "[Increation TileTerrain] Procedural biome & DEM quadtree ready (cache: " << cacheDir << ", z="
              << kMinZoom << ".." << kMaxZoom << ")\n";
    return true;
}

void TileTerrainPass::setGenesisState(const GenesisRenderState& state) noexcept {
    epochParams_.seaLevelM = state.seaLevelOffsetM;
    epochParams_.moistureBias = state.moistureBias;
    epochParams_.floraFactor = state.floraFactor;
    epochParams_.tempBias = state.tempBias;
    epochParams_.lightFactor = state.lightFactor;
    epochParams_.skyClear = state.skyClear;
    epochParams_.landEmergence = state.landEmergence;
    epochParams_.celestialFactor = state.celestialFactor;
}

void TileTerrainPass::setHistoricalYear(int32_t year) noexcept {
    const ChronoPoint pt = ChronoTimeline::evaluate(ChronoTimeline::orderKeyFromYear(year));
    setGenesisState(pt.renderState);
}

bool TileTerrainPass::buildClimateTexture(WgpuContext& gpu, const std::string& climatePath) {
    EarthClimateGrid grid{};
    bool loaded = false;
    if (!climatePath.empty()) {
        std::string err;
        loaded = grid.loadFromFile(climatePath, &err);
        if (loaded) {
            std::cout << "[Increation TileTerrain] Loaded global climate grid: " << climatePath
                      << " (" << grid.width << "x" << grid.height << ")\n";
        } else {
            std::cerr << "[Increation TileTerrain] Climate grid unavailable (" << err
                      << "), using analytical fallback.\n";
        }
    }

    uint32_t w = 256;
    uint32_t h = 128;
    std::vector<uint8_t> rgba;

    if (loaded && grid.valid()) {
        w = grid.width;
        h = grid.height;
        rgba.resize(static_cast<size_t>(w) * h * 4u);
        for (size_t i = 0; i < static_cast<size_t>(w) * h; ++i) {
            rgba[i * 4u + 0u] = grid.temperature[i];
            rgba[i * 4u + 1u] = grid.moisture[i];
            rgba[i * 4u + 2u] = 0u;
            rgba[i * 4u + 3u] = 255u;
        }
    } else {
        rgba.resize(static_cast<size_t>(w) * h * 4u);
        for (uint32_t y = 0; y < h; ++y) {
            const float latDeg = 90.0f - (static_cast<float>(y) + 0.5f) / static_cast<float>(h) * 180.0f;
            const float absLat = std::abs(latDeg);
            const float temp = std::clamp(1.0f - std::pow(absLat / 86.0f, 1.35f), 0.0f, 1.0f);
            // Hadley-cell moisture bands: wet equator, dry subtropics (~20-32 deg), temperate mid-latitudes
            const float eqWet = std::exp(-std::pow(absLat / 14.0f, 2.0f)) * 0.55f;
            const float subDry = std::exp(-std::pow((absLat - 26.0f) / 10.0f, 2.0f)) * 0.42f;
            const float tempWet = std::exp(-std::pow((absLat - 50.0f) / 14.0f, 2.0f)) * 0.32f;
            const float baseMoist = std::clamp(0.42f + eqWet + tempWet - subDry, 0.05f, 0.95f);
            for (uint32_t x = 0; x < w; ++x) {
                const size_t i = static_cast<size_t>(y) * w + x;
                rgba[i * 4u + 0u] = static_cast<uint8_t>(std::lround(temp * 255.0f));
                rgba[i * 4u + 1u] = static_cast<uint8_t>(std::lround(baseMoist * 255.0f));
                rgba[i * 4u + 2u] = 0u;
                rgba[i * 4u + 3u] = 255u;
            }
        }
    }

    WGPUTextureDescriptor td{};
    td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {w, h, 1};
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    climateTex_ = wgpuDeviceCreateTexture(gpu.device(), &td);
    if (!climateTex_) return false;
    climateView_ = wgpuTextureCreateView(climateTex_, nullptr);
    if (!climateView_) return false;

    WGPUTexelCopyTextureInfo dst{};
    dst.texture = climateTex_;
    dst.aspect = WGPUTextureAspect_All;
    WGPUTexelCopyBufferLayout layout{};
    layout.bytesPerRow = w * 4u;
    layout.rowsPerImage = h;
    WGPUExtent3D ext{w, h, 1};
    wgpuQueueWriteTexture(gpu.queue(), &dst, rgba.data(), rgba.size(), &layout, &ext);
    return true;
}

bool TileTerrainPass::buildNoiseTexture(WgpuContext& gpu) {
    // Seamless 256x256 RGBA8 periodic C2 gradient noise texture:
    //   R = 3-octave FBM A (macro/meso/fine biome variation)
    //   G = 3-octave FBM B (independent domain-warp & secondary variation)
    //   B = d(bump)/du * 0.5 + 0.5 (precomputed isotropic micro-normal X)
    //   A = d(bump)/dv * 0.5 + 0.5 (precomputed isotropic micro-normal Z)
    constexpr uint32_t kN = 256u;
    auto hashGrad = [](int xi, int yi, uint32_t seed, float& gx, float& gy) {
        uint32_t h = static_cast<uint32_t>(xi) * 374761393u +
                     static_cast<uint32_t>(yi) * 668265263u +
                     seed * 1442695041u;
        h = (h ^ (h >> 13)) * 1274126177u;
        h ^= (h >> 16);
        const float ang = static_cast<float>(h & 0xFFFFu) * (6.28318530718f / 65536.0f);
        gx = std::cos(ang);
        gy = std::sin(ang);
    };

    auto periodicPerlin = [&](float u, float v, int period, uint32_t seed) -> float {
        const float x = u * static_cast<float>(period);
        const float y = v * static_cast<float>(period);
        const int x0 = static_cast<int>(std::floor(x));
        const int y0 = static_cast<int>(std::floor(y));
        const float fx = x - static_cast<float>(x0);
        const float fy = y - static_cast<float>(y0);

        const int ix0 = ((x0 % period) + period) % period;
        const int iy0 = ((y0 % period) + period) % period;
        const int ix1 = (ix0 + 1) % period;
        const int iy1 = (iy0 + 1) % period;

        float g00x, g00y, g10x, g10y, g01x, g01y, g11x, g11y;
        hashGrad(ix0, iy0, seed, g00x, g00y);
        hashGrad(ix1, iy0, seed, g10x, g10y);
        hashGrad(ix0, iy1, seed, g01x, g01y);
        hashGrad(ix1, iy1, seed, g11x, g11y);

        const float d00 = g00x * fx + g00y * fy;
        const float d10 = g10x * (fx - 1.0f) + g10y * fy;
        const float d01 = g01x * fx + g01y * (fy - 1.0f);
        const float d11 = g11x * (fx - 1.0f) + g11y * (fy - 1.0f);

        // Quintic C2 smoothstep (zero grid-line derivative discontinuities)
        const float ux = fx * fx * fx * (fx * (fx * 6.0f - 15.0f) + 10.0f);
        const float uy = fy * fy * fy * (fy * (fy * 6.0f - 15.0f) + 10.0f);
        const float nx0 = d00 + (d10 - d00) * ux;
        const float nx1 = d01 + (d11 - d01) * ux;
        return 0.5f + 0.5f * std::clamp((nx0 + (nx1 - nx0) * uy) * 1.4142135f, -1.0f, 1.0f);
    };

    auto fbm3Periodic = [&](float u, float v, int basePeriod, uint32_t seed) -> float {
        const float n0 = periodicPerlin(u, v, basePeriod, seed);
        const float n1 = periodicPerlin(u, v, basePeriod * 2, seed + 17u);
        const float n2 = periodicPerlin(u, v, basePeriod * 4, seed + 37u);
        return (n0 * 0.5714286f + n1 * 0.2857143f + n2 * 0.1428571f);
    };

    std::vector<float> bumpField(static_cast<size_t>(kN) * kN);
    std::vector<uint8_t> rgba(static_cast<size_t>(kN) * kN * 4u);

    for (uint32_t y = 0; y < kN; ++y) {
        const float v = static_cast<float>(y) / static_cast<float>(kN);
        for (uint32_t x = 0; x < kN; ++x) {
            const float u = static_cast<float>(x) / static_cast<float>(kN);
            const size_t idx = static_cast<size_t>(y) * kN + x;
            const float r = fbm3Periodic(u, v, 8, 101u);
            const float g = fbm3Periodic(u, v, 8, 307u);
            bumpField[idx] = periodicPerlin(u, v, 16, 709u);
            rgba[idx * 4u + 0u] = static_cast<uint8_t>(std::lround(std::clamp(r, 0.0f, 1.0f) * 255.0f));
            rgba[idx * 4u + 1u] = static_cast<uint8_t>(std::lround(std::clamp(g, 0.0f, 1.0f) * 255.0f));
        }
    }

    // Pack central-difference bump gradient into B, A channels (seamless wrap)
    for (uint32_t y = 0; y < kN; ++y) {
        const uint32_t yPrev = (y + kN - 1u) % kN;
        const uint32_t yNext = (y + 1u) % kN;
        for (uint32_t x = 0; x < kN; ++x) {
            const uint32_t xPrev = (x + kN - 1u) % kN;
            const uint32_t xNext = (x + 1u) % kN;
            const float dx = (bumpField[static_cast<size_t>(y) * kN + xNext] -
                              bumpField[static_cast<size_t>(y) * kN + xPrev]) * 2.5f;
            const float dy = (bumpField[static_cast<size_t>(yNext) * kN + x] -
                              bumpField[static_cast<size_t>(yPrev) * kN + x]) * 2.5f;
            const size_t idx = static_cast<size_t>(y) * kN + x;
            rgba[idx * 4u + 2u] = static_cast<uint8_t>(std::lround(std::clamp(dx * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f));
            rgba[idx * 4u + 3u] = static_cast<uint8_t>(std::lround(std::clamp(dy * 0.5f + 0.5f, 0.0f, 1.0f) * 255.0f));
        }
    }

    WGPUTextureDescriptor td{};
    td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    td.dimension = WGPUTextureDimension_2D;
    td.size = {kN, kN, 1};
    td.format = WGPUTextureFormat_RGBA8Unorm;
    td.mipLevelCount = 1;
    td.sampleCount = 1;
    noiseTex_ = wgpuDeviceCreateTexture(gpu.device(), &td);
    if (!noiseTex_) return false;
    noiseView_ = wgpuTextureCreateView(noiseTex_, nullptr);
    if (!noiseView_) return false;

    WGPUTexelCopyTextureInfo dst{};
    dst.texture = noiseTex_;
    dst.aspect = WGPUTextureAspect_All;
    WGPUTexelCopyBufferLayout layout{};
    layout.bytesPerRow = kN * 4u;
    layout.rowsPerImage = kN;
    WGPUExtent3D ext{kN, kN, 1};
    wgpuQueueWriteTexture(gpu.queue(), &dst, rgba.data(), rgba.size(), &layout, &ext);
    return true;
}

bool TileTerrainPass::buildPipeline(WgpuContext& gpu, const std::string& wgslPath, WGPUTextureFormat targetFormat) {
    const std::string code = readTextFile(wgslPath);
    if (code.empty()) {
        std::cerr << "[Increation TileTerrain] Missing shader: " << wgslPath << "\n";
        return false;
    }

    WGPUShaderSourceWGSL wgsl{};
    wgsl.chain.sType = WGPUSType_ShaderSourceWGSL;
    wgsl.code = makeStrView(code);
    WGPUShaderModuleDescriptor smd{};
    smd.nextInChain = &wgsl.chain;
    smd.label = makeStrViewLit("tile_terrain");
    WGPUShaderModule mod = wgpuDeviceCreateShaderModule(gpu.device(), &smd);
    if (!mod) return false;

    WGPUBindGroupLayoutEntry entries[8]{};
    entries[0].binding = 0;
    entries[0].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[0].buffer.type = WGPUBufferBindingType_Uniform;
    entries[0].buffer.hasDynamicOffset = true;
    entries[0].buffer.minBindingSize = sizeof(TileUniforms);

    entries[1].binding = 1;
    entries[1].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[1].buffer.type = WGPUBufferBindingType_ReadOnlyStorage;

    entries[2].binding = 2;
    entries[2].visibility = WGPUShaderStage_Vertex | WGPUShaderStage_Fragment;
    entries[2].texture.sampleType = WGPUTextureSampleType_Float;
    entries[2].texture.viewDimension = WGPUTextureViewDimension_2D;

    entries[3].binding = 3;
    entries[3].visibility = WGPUShaderStage_Fragment;
    entries[3].texture.sampleType = WGPUTextureSampleType_Float;
    entries[3].texture.viewDimension = WGPUTextureViewDimension_2D;

    entries[4].binding = 4;
    entries[4].visibility = WGPUShaderStage_Fragment;
    entries[4].sampler.type = WGPUSamplerBindingType_Filtering;

    entries[5].binding = 5;
    entries[5].visibility = WGPUShaderStage_Fragment;
    entries[5].sampler.type = WGPUSamplerBindingType_Filtering;

    entries[6].binding = 6;
    entries[6].visibility = WGPUShaderStage_Fragment;
    entries[6].texture.sampleType = WGPUTextureSampleType_Float;
    entries[6].texture.viewDimension = WGPUTextureViewDimension_2D;

    entries[7].binding = 7;
    entries[7].visibility = WGPUShaderStage_Fragment;
    entries[7].sampler.type = WGPUSamplerBindingType_Filtering;

    WGPUBindGroupLayoutDescriptor bgld{};
    bgld.entryCount = 8;
    bgld.entries = entries;
    bindGroupLayout_ = wgpuDeviceCreateBindGroupLayout(gpu.device(), &bgld);

    WGPUPipelineLayoutDescriptor pld{};
    pld.bindGroupLayoutCount = 1;
    pld.bindGroupLayouts = &bindGroupLayout_;
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(gpu.device(), &pld);

    WGPUVertexAttribute attr{};
    attr.format = WGPUVertexFormat_Float32x2;
    attr.offset = 0;
    attr.shaderLocation = 0;

    WGPUVertexBufferLayout vbl{};
    vbl.arrayStride = sizeof(float) * 2;
    vbl.stepMode = WGPUVertexStepMode_Vertex;
    vbl.attributeCount = 1;
    vbl.attributes = &attr;

    WGPUColorTargetState colorTarget{};
    colorTarget.format = targetFormat;
    colorTarget.writeMask = WGPUColorWriteMask_All;

    WGPUFragmentState frag{};
    frag.module = mod;
    frag.entryPoint = makeStrViewLit("fs_main");
    frag.targetCount = 1;
    frag.targets = &colorTarget;

    WGPUDepthStencilState ds{};
    ds.format = WGPUTextureFormat_Depth32Float;
    ds.depthWriteEnabled = WGPUOptionalBool_True;
    ds.depthCompare = WGPUCompareFunction_Less;

    WGPURenderPipelineDescriptor rpd{};
    rpd.label = makeStrViewLit("tile_terrain_pipeline");
    rpd.layout = pl;
    rpd.vertex.module = mod;
    rpd.vertex.entryPoint = makeStrViewLit("vs_main");
    rpd.vertex.bufferCount = 1;
    rpd.vertex.buffers = &vbl;
    rpd.primitive.topology = WGPUPrimitiveTopology_TriangleList;
    rpd.primitive.cullMode = WGPUCullMode_None;
    rpd.depthStencil = &ds;
    rpd.multisample.count = gpu.msaaSamples();
    rpd.multisample.mask = 0xFFFFFFFFu;
    rpd.fragment = &frag;

    pipeline_ = wgpuDeviceCreateRenderPipeline(gpu.device(), &rpd);

    wgpuPipelineLayoutRelease(pl);
    wgpuShaderModuleRelease(mod);
    return pipeline_ != nullptr;
}

bool TileTerrainPass::buildGridMesh(WgpuContext& gpu, uint32_t segs) {
    const uint32_t vx = segs + 1;
    std::vector<float> verts;
    verts.reserve(static_cast<size_t>(vx) * vx * 2u);
    for (uint32_t j = 0; j <= segs; ++j) {
        const float v = static_cast<float>(j) / static_cast<float>(segs);
        for (uint32_t i = 0; i <= segs; ++i) {
            const float u = static_cast<float>(i) / static_cast<float>(segs);
            verts.push_back(u);
            verts.push_back(v);
        }
    }

    std::vector<uint32_t> indices;
    indices.reserve(static_cast<size_t>(segs) * segs * 6u);
    for (uint32_t j = 0; j < segs; ++j) {
        for (uint32_t i = 0; i < segs; ++i) {
            const uint32_t a = j * vx + i;
            const uint32_t b = a + 1;
            const uint32_t c = (j + 1) * vx + i;
            const uint32_t d = c + 1;
            indices.push_back(a); indices.push_back(c); indices.push_back(b);
            indices.push_back(b); indices.push_back(c); indices.push_back(d);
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
    return vertexBuf_ && indexBuf_;
}

bool TileTerrainPass::ensureDepthTarget(WgpuContext& gpu) {
    if (depthView_ && depthW_ == gpu.width() && depthH_ == gpu.height()) return true;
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
    if (depthTex_) depthView_ = wgpuTextureCreateView(depthTex_, nullptr);
    return depthView_ != nullptr;
}

void TileTerrainPass::releaseGpuTile(GpuTile& t) {
    if (t.bindGroup) { wgpuBindGroupRelease(t.bindGroup); t.bindGroup = nullptr; }
    if (t.waterView) { wgpuTextureViewRelease(t.waterView); t.waterView = nullptr; }
    if (t.waterTex) { wgpuTextureRelease(t.waterTex); t.waterTex = nullptr; }
    if (t.heightBuf) { wgpuBufferRelease(t.heightBuf); t.heightBuf = nullptr; }
}

void TileTerrainPass::evictIfNeeded() {
    while (cache_.size() >= kMaxCachedTiles) {
        auto victim = cache_.end();
        uint64_t oldest = UINT64_MAX;
        for (auto it = cache_.begin(); it != cache_.end(); ++it) {
            if (it->first.z <= kMinZoom) continue; // Keep global z=2 base tiles pinned
            if (it->second->lastUsedFrame < oldest) {
                oldest = it->second->lastUsedFrame;
                victim = it;
            }
        }
        if (victim == cache_.end()) break;
        releaseGpuTile(*victim->second);
        cache_.erase(victim);
    }
}

void TileTerrainPass::uploadCompletedTiles(WgpuContext& gpu) {
    std::vector<DecodedTile> ready;
    fetcher_.popCompleted(ready, 4);
    for (auto& dt : ready) {
        if (!dt.valid || cache_.find(dt.key) != cache_.end()) continue;
        evictIfNeeded();

        auto gt = std::make_unique<GpuTile>();
        gt->key = dt.key;
        gt->lastUsedFrame = frameCounter_;
        gt->cpuHeightsM = std::move(dt.heightsM);
        gt->cpuWaterMask = std::move(dt.waterMask);

        // Height storage buffer (256x256 float32)
        const uint64_t hBytes = gt->cpuHeightsM.size() * sizeof(float);
        WGPUBufferDescriptor hbd{};
        hbd.usage = WGPUBufferUsage_Storage | WGPUBufferUsage_CopyDst;
        hbd.size = hBytes;
        gt->heightBuf = wgpuDeviceCreateBuffer(gpu.device(), &hbd);
        wgpuQueueWriteBuffer(gpu.queue(), gt->heightBuf, 0, gt->cpuHeightsM.data(), hBytes);

        // Water/basin classification R8 texture (0 = land, 128 = ancient lake, 255 = ocean)
        {
            WGPUTextureDescriptor td{};
            td.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
            td.dimension = WGPUTextureDimension_2D;
            td.size = {dt.width, dt.height, 1};
            td.format = WGPUTextureFormat_R8Unorm;
            td.mipLevelCount = 1;
            td.sampleCount = 1;
            gt->waterTex = wgpuDeviceCreateTexture(gpu.device(), &td);
            gt->waterView = wgpuTextureCreateView(gt->waterTex, nullptr);

            WGPUTexelCopyTextureInfo dst{};
            dst.texture = gt->waterTex;
            dst.aspect = WGPUTextureAspect_All;
            WGPUTexelCopyBufferLayout layout{};
            layout.bytesPerRow = dt.width;
            layout.rowsPerImage = dt.height;
            WGPUExtent3D ext{dt.width, dt.height, 1};
            wgpuQueueWriteTexture(gpu.queue(), &dst, gt->cpuWaterMask.data(), gt->cpuWaterMask.size(), &layout, &ext);
        }

        WGPUBindGroupEntry bgE[8]{};
        bgE[0].binding = 0; bgE[0].buffer = slotUniformBuf_; bgE[0].size = sizeof(TileUniforms);
        bgE[1].binding = 1; bgE[1].buffer = gt->heightBuf;   bgE[1].size = hBytes;
        bgE[2].binding = 2; bgE[2].textureView = gt->waterView;
        bgE[3].binding = 3; bgE[3].textureView = climateView_;
        bgE[4].binding = 4; bgE[4].sampler = sampler_;
        bgE[5].binding = 5; bgE[5].sampler = climateSampler_;
        bgE[6].binding = 6; bgE[6].textureView = noiseView_;
        bgE[7].binding = 7; bgE[7].sampler = noiseSampler_;

        WGPUBindGroupDescriptor bgd{};
        bgd.layout = bindGroupLayout_;
        bgd.entryCount = 8;
        bgd.entries = bgE;
        gt->bindGroup = wgpuDeviceCreateBindGroup(gpu.device(), &bgd);

        cache_.emplace(dt.key, std::move(gt));
    }
}

Vec3f TileTerrainPass::latLonToWorldKm(double lat, double lon, double elevM, const CameraState& camera) const {
    double camMx = 0.0, camMy = 0.0;
    double ptMx = 0.0, ptMy = 0.0;
    latLonToMercator(camera.lat, camera.lon, camMx, camMy);
    latLonToMercator(lat, lon, ptMx, ptMy);

    const double cosLat = std::max(0.12, std::cos(camera.lat * kPi / 180.0));
    const double scale = cosLat * 0.001;
    const double dmx = wrapDeltaMercX(ptMx - camMx);
    const double dmy = camMy - ptMy; // +Z is South

    return {
        static_cast<float>(dmx * scale),
        static_cast<float>((elevM * verticalExaggeration_) * 0.001),
        static_cast<float>(dmy * scale)
    };
}

float TileTerrainPass::sampleElevationM(double lat, double lon) const {
    double mx = 0.0, my = 0.0;
    latLonToMercator(lat, lon, mx, my);
    const double normX = (mx + kHalfWorldM) / kWorldM;
    const double normY = (kHalfWorldM - my) / kWorldM;

    for (int z = kMaxZoom; z >= kMinZoom; --z) {
        const int n = 1 << z;
        const double fx = normX * n;
        const double fy = normY * n;
        int tx = static_cast<int>(std::floor(fx)) % n;
        if (tx < 0) tx += n;
        const int ty = std::clamp(static_cast<int>(std::floor(fy)), 0, n - 1);

        auto it = cache_.find({z, tx, ty});
        if (it == cache_.end() || it->second->cpuHeightsM.empty()) continue;

        const double u = std::clamp(fx - std::floor(fx), 0.0, 1.0);
        const double v = std::clamp(fy - std::floor(fy), 0.0, 1.0);
        const uint32_t px = std::min(255u, static_cast<uint32_t>(u * 255.0));
        const uint32_t py = std::min(255u, static_cast<uint32_t>(v * 255.0));
        const size_t idx = static_cast<size_t>(py) * 256u + px;
        const float h = it->second->cpuHeightsM[idx];
        const bool isOcean = !it->second->cpuWaterMask.empty() && it->second->cpuWaterMask[idx] >= 200u;
        if (isOcean || epochParams_.seaLevelM > 1.0f) {
            return std::max(h, epochParams_.seaLevelM);
        }
        return h;
    }
    return 0.0f;
}

void TileTerrainPass::computeCameraMatrices(const CameraState& camera,
                                            float aspect,
                                            std::array<float, 16>& outViewProj,
                                            Vec3f& outCamPosKm) const {
    // Camera target is always (0, 0, 0) in camera-centered local km space!
    const float distKm = static_cast<float>(std::max(0.2, camera.altitudeM * 0.001));
    const float pitchRad = static_cast<float>(std::clamp(camera.pitchDeg, 12.0, 89.0) * (kPi / 180.0));
    const float yawRad = static_cast<float>(camera.yawDeg * (kPi / 180.0));

    const float horizKm = distKm * std::cos(pitchRad);
    const float vertKm = distKm * std::sin(pitchRad);

    outCamPosKm = {
        -std::sin(yawRad) * horizKm,
        vertKm,
        std::cos(yawRad) * horizKm
    };

    const auto view = makeLookAt(outCamPosKm, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f});
    const float zNear = std::max(0.05f, distKm * 0.002f);
    const float zFar = std::max(1200.0f, distKm * 14.0f);
    const auto proj = makePerspectiveZO(static_cast<float>(camera.fovDeg * kPi / 180.0), aspect, zNear, zFar);
    outViewProj = matMul(proj, view);
}

bool TileTerrainPass::projectLatLonToScreen(double lat, double lon, double elevM,
                                            const CameraState& camera,
                                            uint32_t viewportW, uint32_t viewportH,
                                            float& outScreenX, float& outScreenY) const {
    if (viewportW == 0 || viewportH == 0) return false;
    std::array<float, 16> vp{};
    Vec3f camPos{};
    computeCameraMatrices(camera, static_cast<float>(viewportW) / static_cast<float>(viewportH), vp, camPos);

    const Vec3f w = latLonToWorldKm(lat, lon, elevM, camera);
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

void TileTerrainPass::render(WgpuContext& gpu,
                             WGPUCommandEncoder encoder,
                             WGPUTextureView colorTarget,
                             WGPUTextureView msaaView,
                             const CameraState& camera,
                             double timeSec,
                             const std::array<float, 4>& clipPlane) {
    if (!ready_ || !ensureDepthTarget(gpu)) return;
    ++frameCounter_;
    uploadCompletedTiles(gpu);

    std::array<float, 16> vp{};
    Vec3f camPos{};
    const float aspect = static_cast<float>(gpu.width()) / static_cast<float>(std::max(1u, gpu.height()));
    computeCameraMatrices(camera, aspect, vp, camPos);

    // Pick desired Web Mercator zoom level from camera altitude
    const double cosLat = std::max(0.15, std::cos(camera.lat * kPi / 180.0));
    const double worldCircumAtLatM = kWorldM * cosLat;
    const double desiredTileM = std::max(1500.0, camera.altitudeM * 0.62);
    const int desiredZ = std::clamp(static_cast<int>(std::round(std::log2(worldCircumAtLatM / desiredTileM))),
                                    kMinZoom, kMaxZoom);
    if (desiredZ != activeZoom_) {
        fetcher_.pruneStaleZoom(desiredZ, kMinZoom);
    }
    activeZoom_ = desiredZ;

    double camMx = 0.0, camMy = 0.0;
    latLonToMercator(camera.lat, camera.lon, camMx, camMy);

    const int n = 1 << desiredZ;
    const double tileMercSpan = kWorldM / static_cast<double>(n);
    const int centerTx = static_cast<int>(std::floor((camMx + kHalfWorldM) / tileMercSpan));
    const int centerTy = static_cast<int>(std::floor((kHalfWorldM - camMy) / tileMercSpan));

    // Grid radius around camera center (7x7 max = 49 slots <= kMaxDrawSlots=64)
    const int radX = (desiredZ <= 3) ? 2 : 3;
    const int radY = (desiredZ <= 3) ? 2 : 3;

    const float azRad = sunAzimuthDeg_ * static_cast<float>(kPi / 180.0);
    const float elRad = sunElevationDeg_ * static_cast<float>(kPi / 180.0);
    const float cosEl = std::cos(elRad);
    const double kmScale = cosLat * 0.001;
    const float tileSpanKm = static_cast<float>(tileMercSpan * kmScale);

    struct DrawCmd {
        GpuTile* tile = nullptr;
        uint32_t dynOffset = 0;
    };
    std::vector<DrawCmd> draws;
    draws.reserve(kMaxDrawSlots);

    std::vector<uint8_t> uniformScratch(static_cast<size_t>(kMaxDrawSlots) * kUniformStride, 0);

    auto tileVisibleInFrustum = [&](float cxKm, float czKm, float halfSpanKm) -> bool {
        // Test 8 AABB corners against clip planes (generous Y bounds for bathymetry & exaggerated peaks)
        const float xs[2] = {cxKm - halfSpanKm, cxKm + halfSpanKm};
        const float ys[2] = {-20.0f, 35.0f};
        const float zs[2] = {czKm - halfSpanKm, czKm + halfSpanKm};
        int outLeft = 0, outRight = 0, outBot = 0, outTop = 0, outNear = 0, outFar = 0;
        for (int ix = 0; ix < 2; ++ix) {
            for (int iy = 0; iy < 2; ++iy) {
                for (int iz = 0; iz < 2; ++iz) {
                    const float x = xs[ix], y = ys[iy], z = zs[iz];
                    const float cx = vp[0] * x + vp[4] * y + vp[8] * z + vp[12];
                    const float cy = vp[1] * x + vp[5] * y + vp[9] * z + vp[13];
                    const float cz = vp[2] * x + vp[6] * y + vp[10] * z + vp[14];
                    const float cw = vp[3] * x + vp[7] * y + vp[11] * z + vp[15];
                    if (cx < -cw) ++outLeft;
                    if (cx >  cw) ++outRight;
                    if (cy < -cw) ++outBot;
                    if (cy >  cw) ++outTop;
                    if (cz < 0.0f) ++outNear;
                    if (cz >  cw) ++outFar;
                }
            }
        }
        return !(outLeft == 8 || outRight == 8 || outBot == 8 || outTop == 8 || outNear == 8 || outFar == 8);
    };

    const bool allowNewFetches = (camera.globeBlend < 0.75);

    for (int dy = -radY; dy <= radY && draws.size() < kMaxDrawSlots; ++dy) {
        const int ty = centerTy + dy;
        if (ty < 0 || ty >= n) continue;

        for (int dx = -radX; dx <= radX && draws.size() < kMaxDrawSlots; ++dx) {
            const int rawTx = centerTx + dx;
            int tx = rawTx % n;
            if (tx < 0) tx += n;

            // Compute exact tile center in camera-centered km space (seamless 360 wrap!)
            const double tileCenterMx = -kHalfWorldM + (static_cast<double>(tx) + 0.5) * tileMercSpan;
            const double tileCenterMy =  kHalfWorldM - (static_cast<double>(ty) + 0.5) * tileMercSpan;
            const double dmx = wrapDeltaMercX(tileCenterMx - camMx);
            const double dmy = camMy - tileCenterMy;
            const float tileCenterXKm = static_cast<float>(dmx * kmScale);
            const float tileCenterZKm = static_cast<float>(dmy * kmScale);

            // Frustum-cull offscreen tiles (saves ~50-65% of draws & avoids fetching invisible tiles)
            if (!tileVisibleInFrustum(tileCenterXKm, tileCenterZKm, tileSpanKm * 0.52f)) {
                continue;
            }

            const TileKey wantKey{desiredZ, tx, ty};
            GpuTile* renderTile = nullptr;
            float u0 = 0.0f, v0 = 0.0f, u1 = 1.0f, v1 = 1.0f;

            auto it = cache_.find(wantKey);
            if (it != cache_.end()) {
                renderTile = it->second.get();
                renderTile->lastUsedFrame = frameCounter_;
            } else {
                // Request desired tile (center tiles get high priority)
                if (allowNewFetches) {
                    const bool highPrio = (std::abs(dx) <= 1 && std::abs(dy) <= 1);
                    fetcher_.requestTile(wantKey, highPrio);
                }

                // Walk up quadtree for immediate zero-hole parent fallback
                for (int az = desiredZ - 1; az >= kMinZoom; --az) {
                    const int shift = desiredZ - az;
                    const int ax = tx >> shift;
                    const int ay = ty >> shift;
                    auto ait = cache_.find({az, ax, ay});
                    if (ait != cache_.end()) {
                        renderTile = ait->second.get();
                        renderTile->lastUsedFrame = frameCounter_;
                        const float subScale = 1.0f / static_cast<float>(1 << shift);
                        u0 = static_cast<float>(tx - (ax << shift)) * subScale;
                        v0 = static_cast<float>(ty - (ay << shift)) * subScale;
                        u1 = u0 + subScale;
                        v1 = v0 + subScale;
                        break;
                    }
                }
            }

            if (!renderTile) continue;

            TileUniforms tu{};
            std::memcpy(tu.viewProj, vp.data(), sizeof(tu.viewProj));
            tu.cameraPosKm[0] = camPos.x;
            tu.cameraPosKm[1] = camPos.y;
            tu.cameraPosKm[2] = camPos.z;
            tu.cameraPosKm[3] = static_cast<float>(timeSec);

            tu.sunDir[0] = std::sin(azRad) * cosEl;
            tu.sunDir[1] = std::sin(elRad);
            tu.sunDir[2] = -std::cos(azRad) * cosEl;
            tu.sunDir[3] = verticalExaggeration_;

            tu.tileRectKm[0] = tileCenterXKm;
            tu.tileRectKm[1] = tileCenterZKm;
            tu.tileRectKm[2] = tileSpanKm;
            tu.tileRectKm[3] = tileSpanKm;

            tu.uvSubrect[0] = u0;
            tu.uvSubrect[1] = v0;
            tu.uvSubrect[2] = u1;
            tu.uvSubrect[3] = v1;

            tu.waterDeep[0] = 0.055f; tu.waterDeep[1] = 0.133f; tu.waterDeep[2] = 0.188f; tu.waterDeep[3] = 1.0f;
            tu.waterShallow[0] = 0.122f; tu.waterShallow[1] = 0.353f; tu.waterShallow[2] = 0.361f; tu.waterShallow[3] = 1.0f;
            tu.clipPlane[0] = clipPlane[0];
            tu.clipPlane[1] = clipPlane[1];
            tu.clipPlane[2] = clipPlane[2];
            tu.clipPlane[3] = clipPlane[3];

            const double invN = 1.0 / static_cast<double>(n);
            const double lonMin = (static_cast<double>(tx) * invN) * 360.0 - 180.0;
            const double lonMax = (static_cast<double>(tx + 1) * invN) * 360.0 - 180.0;
            const double latMax = std::atan(std::sinh(kPi * (1.0 - 2.0 * static_cast<double>(ty) * invN))) * (180.0 / kPi);
            const double latMin = std::atan(std::sinh(kPi * (1.0 - 2.0 * static_cast<double>(ty + 1) * invN))) * (180.0 / kPi);
            tu.geoBounds[0] = static_cast<float>(lonMin);
            tu.geoBounds[1] = static_cast<float>(lonMax);
            tu.geoBounds[2] = static_cast<float>(latMax);
            tu.geoBounds[3] = static_cast<float>(latMin);

            tu.epochParams[0] = epochParams_.seaLevelM;
            tu.epochParams[1] = epochParams_.moistureBias;
            tu.epochParams[2] = epochParams_.floraFactor;
            tu.epochParams[3] = epochParams_.tempBias;

            tu.genesisParams[0] = epochParams_.lightFactor;
            tu.genesisParams[1] = epochParams_.skyClear;
            tu.genesisParams[2] = epochParams_.landEmergence;
            tu.genesisParams[3] = epochParams_.celestialFactor;

            const uint32_t slotIdx = static_cast<uint32_t>(draws.size());
            const uint32_t offset = slotIdx * kUniformStride;
            std::memcpy(uniformScratch.data() + offset, &tu, sizeof(TileUniforms));
            draws.push_back({renderTile, offset});
        }
    }

    if (!draws.empty()) {
        wgpuQueueWriteBuffer(gpu.queue(), slotUniformBuf_, 0, uniformScratch.data(),
                             static_cast<uint64_t>(draws.size()) * kUniformStride);
    }

    WGPURenderPassColorAttachment colorAtt{};
    colorAtt.view = (msaaView != nullptr) ? msaaView : colorTarget;
    colorAtt.resolveTarget = (msaaView != nullptr) ? colorTarget : nullptr;
    colorAtt.depthSlice = WGPU_DEPTH_SLICE_UNDEFINED;
    colorAtt.loadOp = WGPULoadOp_Clear;
    colorAtt.storeOp = WGPUStoreOp_Store;
    colorAtt.clearValue = {0.055, 0.133, 0.188, 1.0};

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
    wgpuRenderPassEncoderSetVertexBuffer(pass, 0, vertexBuf_, 0, WGPU_WHOLE_SIZE);
    wgpuRenderPassEncoderSetIndexBuffer(pass, indexBuf_, WGPUIndexFormat_Uint32, 0, WGPU_WHOLE_SIZE);

    for (const auto& d : draws) {
        wgpuRenderPassEncoderSetBindGroup(pass, 0, d.tile->bindGroup, 1, &d.dynOffset);
        wgpuRenderPassEncoderDrawIndexed(pass, indexCount_, 1, 0, 0, 0);
    }

    wgpuRenderPassEncoderEnd(pass);
    wgpuRenderPassEncoderRelease(pass);
}

void TileTerrainPass::shutdown() {
    ready_ = false;
    fetcher_.stop();
    for (auto& kv : cache_) {
        releaseGpuTile(*kv.second);
    }
    cache_.clear();
    if (pipeline_) { wgpuRenderPipelineRelease(pipeline_); pipeline_ = nullptr; }
    if (bindGroupLayout_) { wgpuBindGroupLayoutRelease(bindGroupLayout_); bindGroupLayout_ = nullptr; }
    if (depthView_) { wgpuTextureViewRelease(depthView_); depthView_ = nullptr; }
    if (depthTex_) { wgpuTextureRelease(depthTex_); depthTex_ = nullptr; }
    if (noiseView_) { wgpuTextureViewRelease(noiseView_); noiseView_ = nullptr; }
    if (noiseTex_) { wgpuTextureRelease(noiseTex_); noiseTex_ = nullptr; }
    if (noiseSampler_) { wgpuSamplerRelease(noiseSampler_); noiseSampler_ = nullptr; }
    if (climateView_) { wgpuTextureViewRelease(climateView_); climateView_ = nullptr; }
    if (climateTex_) { wgpuTextureRelease(climateTex_); climateTex_ = nullptr; }
    if (climateSampler_) { wgpuSamplerRelease(climateSampler_); climateSampler_ = nullptr; }
    if (sampler_) { wgpuSamplerRelease(sampler_); sampler_ = nullptr; }
    if (indexBuf_) { wgpuBufferRelease(indexBuf_); indexBuf_ = nullptr; }
    if (vertexBuf_) { wgpuBufferRelease(vertexBuf_); vertexBuf_ = nullptr; }
    if (slotUniformBuf_) { wgpuBufferRelease(slotUniformBuf_); slotUniformBuf_ = nullptr; }
}

} // namespace increation
