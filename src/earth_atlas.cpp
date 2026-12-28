#include "increation/earth_atlas.hpp"
#include "increation/history_chronicle.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>

namespace increation {

namespace {

inline float hash2D(int ix, int iz, uint32_t seed) noexcept {
    uint32_t h = static_cast<uint32_t>(ix) * 374761393u +
                 static_cast<uint32_t>(iz) * 668265263u +
                 seed * 2147483647u;
    h = (h ^ (h >> 13u)) * 1274126177u;
    h ^= (h >> 16u);
    return static_cast<float>(h & 0x00FFFFFFu) / static_cast<float>(0x01000000u);
}

inline int wrapModInt(int v, int period) noexcept {
    const int r = v % period;
    return (r < 0) ? (r + period) : r;
}

inline float valueNoise2D(float x, float z, uint32_t seed, int periodX = 0) noexcept {
    const int ix = static_cast<int>(std::floor(x));
    const int iz = static_cast<int>(std::floor(z));
    const float fx = x - static_cast<float>(ix);
    const float fz = z - static_cast<float>(iz);
    const float ux = fx * fx * (3.0f - 2.0f * fx);
    const float uz = fz * fz * (3.0f - 2.0f * fz);

    const int ix0 = (periodX > 0) ? wrapModInt(ix, periodX) : ix;
    const int ix1 = (periodX > 0) ? wrapModInt(ix + 1, periodX) : (ix + 1);

    const float a = hash2D(ix0, iz, seed);
    const float b = hash2D(ix1, iz, seed);
    const float c = hash2D(ix0, iz + 1, seed);
    const float d = hash2D(ix1, iz + 1, seed);

    const float ab = a + (b - a) * ux;
    const float cd = c + (d - c) * ux;
    return ab + (cd - ab) * uz;
}

template <typename T>
float sampleGridBilinear(const std::vector<T>& data,
                         uint32_t width,
                         uint32_t height,
                         const GeoBounds& bounds,
                         LatLon geo) noexcept {
    const double lonSpan = std::max(1e-6, bounds.maxLonDeg - bounds.minLonDeg);
    const double latSpan = std::max(1e-6, bounds.maxLatDeg - bounds.minLatDeg);

    double u = (geo.lonDeg - bounds.minLonDeg) / lonSpan;
    double v = (bounds.maxLatDeg - geo.latDeg) / latSpan;

    if (bounds.wrapLongitude) {
        u = u - std::floor(u);
    } else {
        u = std::clamp(u, 0.0, 1.0);
    }
    v = std::clamp(v, 0.0, 1.0);

    uint32_t x0 = 0;
    uint32_t x1 = 0;
    float tx = 0.0f;
    if (bounds.wrapLongitude && width > 1u) {
        // Pixel-center wrapping so column (width-1) blends seamlessly into column 0 across +/-180 deg
        double fx = u * static_cast<double>(width) - 0.5;
        if (fx < 0.0) fx += static_cast<double>(width);
        const double fxFloor = std::floor(fx);
        x0 = static_cast<uint32_t>(fxFloor) % width;
        x1 = (x0 + 1u) % width;
        tx = static_cast<float>(fx - fxFloor);
    } else {
        const double fx = u * static_cast<double>(width - 1);
        const double fxFloor = std::floor(fx);
        x0 = static_cast<uint32_t>(fxFloor);
        x1 = std::min(x0 + 1u, width - 1u);
        tx = static_cast<float>(fx - fxFloor);
    }

    const double fy = v * static_cast<double>(height - 1);
    const uint32_t y0 = static_cast<uint32_t>(std::floor(fy));
    const uint32_t y1 = std::min(y0 + 1u, height - 1u);
    const float ty = static_cast<float>(fy - static_cast<double>(y0));

    const float v00 = static_cast<float>(data[static_cast<size_t>(y0) * width + x0]);
    const float v10 = static_cast<float>(data[static_cast<size_t>(y0) * width + x1]);
    const float v01 = static_cast<float>(data[static_cast<size_t>(y1) * width + x0]);
    const float v11 = static_cast<float>(data[static_cast<size_t>(y1) * width + x1]);

    const float top = v00 + (v10 - v00) * tx;
    const float bot = v01 + (v11 - v01) * tx;
    return top + (bot - top) * ty;
}

} // namespace

float EarthDemGrid::sampleMeters(LatLon geo) const noexcept {
    if (!valid()) {
        return 0.0f;
    }
    return sampleGridBilinear(elevationMeters, width, height, bounds, geo);
}

bool EarthDemGrid::loadFromFile(const std::string& filePath, std::string* outError) {
    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs) {
        if (outError) *outError = "Could not open DEM file: " + filePath;
        return false;
    }

    char magic[8]{};
    uint32_t w = 0, h = 0, flags = 0;
    double minLat = 0.0, maxLat = 0.0, minLon = 0.0, maxLon = 0.0;

    ifs.read(magic, 8);
    ifs.read(reinterpret_cast<char*>(&w), sizeof(w));
    ifs.read(reinterpret_cast<char*>(&h), sizeof(h));
    ifs.read(reinterpret_cast<char*>(&flags), sizeof(flags));
    ifs.read(reinterpret_cast<char*>(&minLat), sizeof(minLat));
    ifs.read(reinterpret_cast<char*>(&maxLat), sizeof(maxLat));
    ifs.read(reinterpret_cast<char*>(&minLon), sizeof(minLon));
    ifs.read(reinterpret_cast<char*>(&maxLon), sizeof(maxLon));

    if (!ifs || std::memcmp(magic, "INCRDEM1", 8) != 0 || w == 0 || h == 0 || w > 16384 || h > 16384) {
        if (outError) *outError = "Invalid INCRDEM1 header in: " + filePath;
        return false;
    }

    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<int16_t> buf(count);
    ifs.read(reinterpret_cast<char*>(buf.data()), static_cast<std::streamsize>(count * sizeof(int16_t)));
    if (!ifs) {
        if (outError) *outError = "Truncated DEM payload in: " + filePath;
        return false;
    }

    width = w;
    height = h;
    bounds = GeoBounds{minLat, maxLat, minLon, maxLon, (flags & 1u) != 0u};
    elevationMeters = std::move(buf);
    return true;
}

float EarthClimateGrid::sampleTemperature(LatLon geo) const noexcept {
    if (!valid()) {
        // Fallback latitude-based temperature approximation when no climate grid is loaded
        const float absLat = static_cast<float>(std::abs(geo.latDeg));
        return std::clamp(1.0f - (absLat / 85.0f), 0.0f, 1.0f);
    }
    return sampleGridBilinear(temperature, width, height, bounds, geo) / 255.0f;
}

float EarthClimateGrid::sampleMoisture(LatLon geo) const noexcept {
    if (!valid()) {
        return 0.5f;
    }
    return sampleGridBilinear(moisture, width, height, bounds, geo) / 255.0f;
}

bool EarthClimateGrid::loadFromFile(const std::string& filePath, std::string* outError) {
    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs) {
        if (outError) *outError = "Could not open climate file: " + filePath;
        return false;
    }

    char magic[8]{};
    uint32_t w = 0, h = 0, flags = 0;
    double minLat = 0.0, maxLat = 0.0, minLon = 0.0, maxLon = 0.0;

    ifs.read(magic, 8);
    ifs.read(reinterpret_cast<char*>(&w), sizeof(w));
    ifs.read(reinterpret_cast<char*>(&h), sizeof(h));
    ifs.read(reinterpret_cast<char*>(&flags), sizeof(flags));
    ifs.read(reinterpret_cast<char*>(&minLat), sizeof(minLat));
    ifs.read(reinterpret_cast<char*>(&maxLat), sizeof(maxLat));
    ifs.read(reinterpret_cast<char*>(&minLon), sizeof(minLon));
    ifs.read(reinterpret_cast<char*>(&maxLon), sizeof(maxLon));

    if (!ifs || std::memcmp(magic, "INCRCLM1", 8) != 0 || w == 0 || h == 0 || w > 8192 || h > 8192) {
        if (outError) *outError = "Invalid INCRCLM1 header in: " + filePath;
        return false;
    }

    const size_t count = static_cast<size_t>(w) * static_cast<size_t>(h);
    std::vector<uint8_t> temp(count);
    std::vector<uint8_t> moist(count);
    ifs.read(reinterpret_cast<char*>(temp.data()), static_cast<std::streamsize>(count));
    ifs.read(reinterpret_cast<char*>(moist.data()), static_cast<std::streamsize>(count));
    if (!ifs) {
        if (outError) *outError = "Truncated climate payload in: " + filePath;
        return false;
    }

    width = w;
    height = h;
    bounds = GeoBounds{minLat, maxLat, minLon, maxLon, (flags & 1u) != 0u};
    temperature = std::move(temp);
    moisture = std::move(moist);
    return true;
}

bool EarthAtlas::loadDemFromFile(const std::string& filePath, std::string* outError) {
    EarthDemGrid loaded{};
    if (!loaded.loadFromFile(filePath, outError)) {
        return false;
    }
    dem_ = std::move(loaded);
    return true;
}

bool EarthAtlas::loadClimateFromFile(const std::string& filePath, std::string* outError) {
    EarthClimateGrid loaded{};
    if (!loaded.loadFromFile(filePath, outError)) {
        return false;
    }
    climate_ = std::move(loaded);
    return true;
}

bool EarthAtlas::loadRiversFromFile(const std::string& filePath, std::string* outError) {
    std::ifstream ifs(filePath, std::ios::binary);
    if (!ifs) {
        if (outError) *outError = "Could not open rivers file: " + filePath;
        return false;
    }

    char magic[8]{};
    uint32_t riverCount = 0;
    uint32_t reserved = 0;
    ifs.read(magic, 8);
    ifs.read(reinterpret_cast<char*>(&riverCount), sizeof(riverCount));
    ifs.read(reinterpret_cast<char*>(&reserved), sizeof(reserved));
    if (!ifs || std::memcmp(magic, "INCRRVR1", 8) != 0 || riverCount > 65536u) {
        if (outError) *outError = "Invalid INCRRVR1 header in: " + filePath;
        return false;
    }

    std::vector<MajorRiver> loaded;
    loaded.reserve(riverCount);
    for (uint32_t i = 0; i < riverCount; ++i) {
        uint16_t idLen = 0, nameLen = 0;
        ifs.read(reinterpret_cast<char*>(&idLen), sizeof(idLen));
        std::string id(idLen, '\0');
        if (idLen > 0) ifs.read(id.data(), idLen);

        ifs.read(reinterpret_cast<char*>(&nameLen), sizeof(nameLen));
        std::string name(nameLen, '\0');
        if (nameLen > 0) ifs.read(name.data(), nameLen);

        float widthMeters = 1.5f;
        uint32_t wpCount = 0;
        ifs.read(reinterpret_cast<char*>(&widthMeters), sizeof(widthMeters));
        ifs.read(reinterpret_cast<char*>(&wpCount), sizeof(wpCount));
        if (!ifs || wpCount > 100000u) {
            if (outError) *outError = "Corrupt river record in: " + filePath;
            return false;
        }

        MajorRiver r{};
        r.id = std::move(id);
        r.displayName = std::move(name);
        r.baseWidthMeters = widthMeters;
        r.waypoints.resize(wpCount);
        for (uint32_t w = 0; w < wpCount; ++w) {
            float latF = 0.0f, lonF = 0.0f;
            ifs.read(reinterpret_cast<char*>(&latF), sizeof(latF));
            ifs.read(reinterpret_cast<char*>(&lonF), sizeof(lonF));
            r.waypoints[w] = LatLon{static_cast<double>(latF), static_cast<double>(lonF)};
        }
        if (!ifs) {
            if (outError) *outError = "Truncated river waypoints in: " + filePath;
            return false;
        }
        loaded.push_back(std::move(r));
    }

    rivers_ = std::move(loaded);
    rebuildRiverCache();
    return true;
}

void EarthAtlas::rebuildRiverCache() {
    cachedRivers_.clear();
    cachedRivers_.reserve(rivers_.size());
    const bool wrapLon = projection_.bounds.wrapLongitude && projection_.worldWidth > 0.0f;
    const float halfW = projection_.worldWidth * 0.5f;

    auto flushChain = [&](float baseWidth, std::vector<Vec2f>& pts) {
        if (pts.size() < 2) {
            pts.clear();
            return;
        }
        CachedRiverWorld cr{};
        cr.baseWidthMeters = baseWidth;
        cr.minX = 1e30f; cr.maxX = -1e30f;
        cr.minZ = 1e30f; cr.maxZ = -1e30f;
        for (const auto& p : pts) {
            cr.minX = std::min(cr.minX, p.x);
            cr.maxX = std::max(cr.maxX, p.x);
            cr.minZ = std::min(cr.minZ, p.y);
            cr.maxZ = std::max(cr.maxZ, p.y);
        }
        cr.pts = std::move(pts);
        pts.clear();
        cachedRivers_.push_back(std::move(cr));
    };

    for (const auto& river : rivers_) {
        if (river.waypoints.size() < 2) continue;
        std::vector<Vec2f> chain;
        chain.reserve(river.waypoints.size());
        for (const auto& wp : river.waypoints) {
            const Vec2f p = projection_.latLonToWorld(wp);
            if (wrapLon && !chain.empty() && std::abs(p.x - chain.back().x) > halfW) {
                // Split river cleanly at antimeridian (+/-180 deg) so no phantom line spans the globe
                flushChain(river.baseWidthMeters, chain);
            }
            chain.push_back(p);
        }
        flushChain(river.baseWidthMeters, chain);
    }
}

float ClimateEpochModel::seaLevelOffsetMeters(HistoricalYear year) const noexcept {
    // Simple piecewise approximation:
    // -20000 BCE (Last Glacial Maximum): ~ -120m
    //  -8000 BCE (Early Holocene):       ~ -20m
    //  -4000 BCE .. Present:             ~ 0m
    if (year <= -20000) {
        return -120.0f;
    }
    if (year < -8000) {
        const float t = static_cast<float>(year + 20000) / 12000.0f;
        return -120.0f + t * 100.0f;
    }
    if (year < -4000) {
        const float t = static_cast<float>(year + 8000) / 4000.0f;
        return -20.0f + t * 20.0f;
    }
    return 0.0f;
}

float ClimateEpochModel::moistureDelta(LatLon geo, HistoricalYear year) const noexcept {
    // African Humid Period ("Green Sahara"): ~9000 BCE to ~3500 BCE
    if (year >= -9000 && year <= -3500 &&
        geo.latDeg >= 14.0 && geo.latDeg <= 32.0 &&
        geo.lonDeg >= -16.0 && geo.lonDeg <= 35.0) {
        return 0.35f;
    }
    return 0.0f;
}

float ClimateEpochModel::temperatureDelta(LatLon /*geo*/, HistoricalYear year) const noexcept {
    // Little Ice Age (~1350 CE to ~1850 CE)
    if (year >= 1350 && year <= 1850) {
        return -0.05f;
    }
    return 0.0f;
}

float EarthAtlas::fractalDetailMeters(Vec2f worldXZ) const noexcept {
    // 3-octave deterministic FBM to add organic coastline jaggedness & gentle foothill undulation.
    // When wrapLongitude is enabled, snap each octave's X frequency to an integer period over worldWidth
    // so chunks across +/-180 deg have bit-for-bit continuous elevation and normals.
    const bool wrapLon = projection_.bounds.wrapLongitude && projection_.worldWidth > 0.0f;
    float n = 0.0f;
    float amp = 18.0f;
    float freq = 0.08f;
    for (int octave = 0; octave < 3; ++octave) {
        int periodX = 0;
        float freqX = freq;
        if (wrapLon) {
            periodX = std::max(1, static_cast<int>(std::round(projection_.worldWidth * freq)));
            freqX = static_cast<float>(periodX) / projection_.worldWidth;
        }
        const float v = valueNoise2D(worldXZ.x * freqX, worldXZ.y * freq,
                                     detailSeed_ + static_cast<uint32_t>(octave) * 101u, periodX);
        n += (v * 2.0f - 1.0f) * amp;
        amp *= 0.5f;
        freq *= 2.07f;
    }
    return n;
}

float EarthAtlas::ridgedMountainDetailMeters(Vec2f worldXZ, float baseMeters) const noexcept {
    // Elevation-gated 4-octave ridged multifractal so plains stay calm while hills & mountain ranges
    // develop crisp dendritic ridges, spurs, and carved valleys for physical shaded-relief maps.
    if (baseMeters <= 45.0f) {
        return 0.0f;
    }
    const float tMask = std::clamp((baseMeters - 45.0f) / 650.0f, 0.0f, 1.0f);
    const float reliefMask = tMask * tMask * (3.0f - 2.0f * tMask);
    const bool wrapLon = projection_.bounds.wrapLongitude && projection_.worldWidth > 0.0f;

    float ridgedSum = 0.0f;
    float weight = 1.0f;
    float amp = 0.54f;
    float freq = 0.095f;
    // Slight periodic domain warp breaks up axis-aligned noise artifacts along long mountain chains
    const float warpFreq = 0.045f;
    const int warpPeriodX = wrapLon ? std::max(1, static_cast<int>(std::round(projection_.worldWidth * warpFreq))) : 0;
    const float warpFreqX = wrapLon ? (static_cast<float>(warpPeriodX) / projection_.worldWidth) : warpFreq;
    const float warpX = (valueNoise2D(worldXZ.x * warpFreqX, worldXZ.y * warpFreq, detailSeed_ + 733u, warpPeriodX) - 0.5f) * 6.5f;
    const float warpZ = (valueNoise2D(worldXZ.x * warpFreqX + 19.3f, worldXZ.y * warpFreq - 11.7f, detailSeed_ + 919u, warpPeriodX) - 0.5f) * 6.5f;
    const float wx = worldXZ.x + warpX;
    const float wz = worldXZ.y + warpZ;

    for (int octave = 0; octave < 4; ++octave) {
        int periodX = 0;
        float freqX = freq;
        if (wrapLon) {
            periodX = std::max(1, static_cast<int>(std::round(projection_.worldWidth * freq)));
            freqX = static_cast<float>(periodX) / projection_.worldWidth;
        }
        const float v = valueNoise2D(wx * freqX, wz * freq,
                                     detailSeed_ + 409u + static_cast<uint32_t>(octave) * 137u, periodX);
        float r = 1.0f - std::abs(v * 2.0f - 1.0f);
        r = r * r * weight;
        weight = std::clamp(r * 1.65f, 0.25f, 1.0f);
        ridgedSum += r * amp;
        amp *= 0.48f;
        freq *= 2.12f;
    }

    // Center around 0 so valleys carve slightly below the base ridge and peaks rise sharply above
    const float centered = ridgedSum - 0.36f;
    const float scaleMeters = reliefMask * (160.0f + baseMeters * 0.42f);
    return centered * scaleMeters;
}

BiomeId EarthAtlas::classifyBiome(float relElevMeters,
                                  float temperature01,
                                  float moisture01) noexcept {
    if (relElevMeters < -150.0f) {
        return BiomeId::OceanDeep;
    }
    if (relElevMeters <= 0.0f) {
        return BiomeId::CoastalShoals;
    }
    if (relElevMeters < 18.0f && moisture01 > 0.68f) {
        return BiomeId::SaltMarsh;
    }
    if (relElevMeters < 12.0f) {
        return BiomeId::SandyBeach;
    }
    if (relElevMeters > 2200.0f) {
        return BiomeId::AlpinePeak;
    }
    if (temperature01 < 0.14f) {
        return BiomeId::GlacialIce;
    }
    if (temperature01 < 0.28f) {
        return BiomeId::SnowyTundra;
    }
    if (temperature01 < 0.45f) {
        return (moisture01 > 0.35f) ? BiomeId::TaigaPines : BiomeId::AridSteppe;
    }
    if (moisture01 < 0.22f) {
        return (relElevMeters > 700.0f) ? BiomeId::BadlandsCanyon : BiomeId::AridSteppe;
    }
    if (moisture01 > 0.58f) {
        return BiomeId::DeciduousWoodland;
    }
    return BiomeId::LushMeadow;
}

EarthFieldSample EarthAtlas::sampleAt(
    Vec2f worldXZ,
    HistoricalYear year,
    const std::vector<HistoricalTerrainMutation>* activeMutations) const noexcept {
    EarthFieldSample out{};
    const bool wrapLon = projection_.bounds.wrapLongitude && projection_.worldWidth > 0.0f;
    const Vec2f wrappedXZ{wrapLon ? projection_.wrapWorldX(worldXZ.x) : worldXZ.x, worldXZ.y};
    const LatLon geo = projection_.worldToLatLon(wrappedXZ);

    // Polar cap transition (|lat| > 78 deg) into impassable GlacialIce pack sheets
    float polarT = 0.0f;
    if (wrapLon) {
        const double absLat = std::abs(geo.latDeg);
        if (absLat > 78.0) {
            const float pt = static_cast<float>(std::clamp((absLat - 78.0) / 3.5, 0.0, 1.0));
            polarT = pt * pt * (3.0f - 2.0f * pt);
        }
    }

    // 1. Macro DEM + Paleo Sea-Level Shift + Deterministic Fractal & Ridged Mountain Micro-Detail
    const float baseMeters = dem_.sampleMeters(geo);
    const float seaOffset = epochModel_.seaLevelOffsetMeters(year);
    const float shiftedBase = baseMeters - seaOffset;
    const float detailScale = 1.0f - 0.72f * polarT;
    // Guard real-world coastlines so high-frequency FBM never spawns fake islands in shallow seas
    // or floods low-lying deltas/plains (e.g., Nile Delta, Netherlands, Mesopotamia)
    const float coastGuard = std::clamp(std::abs(shiftedBase) / 45.0f, 0.0f, 1.0f);
    const float detail = (fractalDetailMeters(wrappedXZ) * coastGuard +
                          ridgedMountainDetailMeters(wrappedXZ, shiftedBase)) * detailScale;
    float relElevMeters = shiftedBase + detail;

    if (polarT > 0.0f) {
        // Blend high-latitude seas & coasts into continuous polar ice-pack shelves
        const float packShelfMeters = 120.0f + polarT * 380.0f;
        relElevMeters = std::max(relElevMeters, relElevMeters + (packShelfMeters - relElevMeters) * polarT);
    }

    bool isVolcanicBlight = false;
    if (activeMutations) {
        for (const auto& mut : *activeMutations) {
            if (!mut.isActiveAt(year)) continue;
            const double dLatKm = (geo.latDeg - mut.center.latDeg) * 111.0;
            const double cosLat = std::max(0.2, std::cos(mut.center.latDeg * 3.141592653589793 / 180.0));
            double dLonDeg = geo.lonDeg - mut.center.lonDeg;
            if (wrapLon) {
                if (dLonDeg > 180.0) dLonDeg -= 360.0;
                else if (dLonDeg < -180.0) dLonDeg += 360.0;
            }
            const double dLonKm = dLonDeg * 111.0 * cosLat;
            const float distKm = static_cast<float>(std::sqrt(dLatKm * dLatKm + dLonKm * dLonKm));
            if (distKm <= mut.radiusKm) {
                if (mut.op == TerrainMutationOp::VolcanicBlight) {
                    isVolcanicBlight = true;
                } else if (mut.op == TerrainMutationOp::CarveCanal) {
                    relElevMeters = std::min(relElevMeters, -35.0f);
                } else if (mut.op == TerrainMutationOp::LandReclaim) {
                    relElevMeters = std::max(relElevMeters, 15.0f);
                } else if (mut.op == TerrainMutationOp::FloodBasin) {
                    relElevMeters = std::min(relElevMeters, -25.0f);
                }
            }
        }
    }

    // 2. Major River Distance (pre-projected world-space polylines with wrap-aware AABB early-out)
    float bestRiverDistSq = 16.0f * 16.0f; // Only care about rivers within 16m of sample point
    float bestRiverWidth = 0.0f;
    bool hitRiver = false;
    if (relElevMeters > 0.0f && polarT < 0.5f && !cachedRivers_.empty()) {
        const float halfW = projection_.worldWidth * 0.5f;
        for (const auto& river : cachedRivers_) {
            const float pad = std::sqrt(bestRiverDistSq);
            if (wrappedXZ.y < river.minZ - pad || wrappedXZ.y > river.maxZ + pad) {
                continue;
            }
            float sampleX = wrappedXZ.x;
            bool inX = (sampleX >= river.minX - pad && sampleX <= river.maxX + pad);
            if (!inX && wrapLon) {
                if (river.minX < -halfW + pad && (sampleX - projection_.worldWidth) >= river.minX - pad) {
                    sampleX -= projection_.worldWidth;
                    inX = true;
                } else if (river.maxX > halfW - pad && (sampleX + projection_.worldWidth) <= river.maxX + pad) {
                    sampleX += projection_.worldWidth;
                    inX = true;
                }
            }
            if (!inX) continue;

            for (size_t i = 0; i + 1 < river.pts.size(); ++i) {
                const Vec2f p0 = river.pts[i];
                const Vec2f p1 = river.pts[i + 1];
                const float dx = p1.x - p0.x;
                const float dz = p1.y - p0.y;
                const float lenSq = dx * dx + dz * dz;
                float t = 0.0f;
                if (lenSq > 1e-5f) {
                    t = std::clamp(((sampleX - p0.x) * dx + (wrappedXZ.y - p0.y) * dz) / lenSq, 0.0f, 1.0f);
                }
                const float qx = p0.x + dx * t;
                const float qz = p0.y + dz * t;
                const float dSq = (sampleX - qx) * (sampleX - qx) + (wrappedXZ.y - qz) * (wrappedXZ.y - qz);
                if (dSq < bestRiverDistSq) {
                    bestRiverDistSq = dSq;
                    bestRiverWidth = river.baseWidthMeters;
                    hitRiver = true;
                }
            }
        }
    }
    const float bestRiverDist = hitRiver ? std::sqrt(bestRiverDistSq) : 1000.0f;
    out.sdfRiver = bestRiverDist;
    out.riverWidth = bestRiverWidth;

    // Compress real-world meters into sculpted tabletop relief units (0..13.5m) with bold mountain contrast
    out.elevationMeters = relElevMeters;
    if (relElevMeters <= 0.0f) {
        out.elevation = std::max(-3.5f, relElevMeters / 450.0f);
    } else {
        out.elevation = std::min(13.5f, std::pow(relElevMeters / 100.0f, 0.62f) * 1.32f);
        if (bestRiverDist < bestRiverWidth * 1.4f) {
            const float carve = 1.0f - (bestRiverDist / std::max(0.1f, bestRiverWidth * 1.4f));
            out.elevation = std::max(0.05f, out.elevation - carve * 0.45f);
        }
    }

    // Approximate signed coast distance for water-lining shader
    out.sdfCoast = std::clamp(relElevMeters * 0.035f, -24.0f, 24.0f);
    if (polarT > 0.25f) {
        out.sdfCoast = std::max(out.sdfCoast, 4.0f + polarT * 12.0f);
    }

    // 3. Climate + Paleo Epoch Modulator -> BiomeId
    const float temp01 = std::clamp(
        climate_.sampleTemperature(geo) + epochModel_.temperatureDelta(geo, year) -
            std::max(0.0f, relElevMeters) * 0.00008f,
        0.0f, 1.0f);
    const float moist01 = std::clamp(
        climate_.sampleMoisture(geo) + epochModel_.moistureDelta(geo, year),
        0.0f, 1.0f);
    out.temperature01 = temp01;
    out.moisture01 = moist01;

    if (polarT > 0.35f) {
        out.biome = BiomeId::GlacialIce;
    } else if (isVolcanicBlight && relElevMeters > 0.0f) {
        out.biome = BiomeId::CalamityBlight;
    } else {
        out.biome = classifyBiome(relElevMeters, temp01, moist01);
    }
    return out;
}

void EarthAtlas::loadMediterraneanFallback() {
    // Recognizable synthetic Mediterranean Basin (28N..48N, -10W..38E) so the vertical slice
    // renders Italy, Sicily, Greece, Anatolia, Iberia, North Africa, and the Nile before ETOPO1 ingest.
    constexpr uint32_t kDemW = 512;
    constexpr uint32_t kDemH = 256;
    const GeoBounds medBounds{28.0, 48.0, -10.0, 38.0, false};

    EarthDemGrid dem{};
    dem.width = kDemW;
    dem.height = kDemH;
    dem.bounds = medBounds;
    dem.elevationMeters.resize(static_cast<size_t>(kDemW) * kDemH, -1200);

    auto smoothstep = [](double e0, double e1, double x) noexcept -> double {
        double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
        return t * t * (3.0 - 2.0 * t);
    };

    auto gaussBlob = [](double lat, double lon, double cLat, double cLon, double rLat, double rLon, double amp) noexcept -> double {
        double dLat = (lat - cLat) / rLat;
        double dLon = (lon - cLon) / rLon;
        return amp * std::exp(-(dLat * dLat + dLon * dLon));
    };

    auto ridgeSeg = [](double lat, double lon, double lat0, double lon0, double lat1, double lon1, double radiusDeg, double amp) noexcept -> double {
        double dx = lon1 - lon0;
        double dy = lat1 - lat0;
        double lenSq = dx * dx + dy * dy;
        double t = (lenSq > 1e-6) ? std::clamp(((lon - lon0) * dx + (lat - lat0) * dy) / lenSq, 0.0, 1.0) : 0.0;
        double qLon = lon0 + dx * t;
        double qLat = lat0 + dy * t;
        double dSq = ((lon - qLon) * (lon - qLon) * 0.65) + (lat - qLat) * (lat - qLat);
        return amp * std::exp(-dSq / (radiusDeg * radiusDeg));
    };

    for (uint32_t y = 0; y < kDemH; ++y) {
        const double v = static_cast<double>(y) / static_cast<double>(kDemH - 1);
        const double lat = medBounds.maxLatDeg - v * (medBounds.maxLatDeg - medBounds.minLatDeg);
        for (uint32_t x = 0; x < kDemW; ++x) {
            const double u = static_cast<double>(x) / static_cast<double>(kDemW - 1);
            const double lon = medBounds.minLonDeg + u * (medBounds.maxLonDeg - medBounds.minLonDeg);

            double h = -1100.0;

            // Continental Europe north of the Mediterranean
            double europeCoastLat = 43.2;
            if (lon < 3.0) europeCoastLat = 36.4 + smoothstep(-5.5, 3.0, lon) * 5.8;      // Iberia
            else if (lon < 8.5) europeCoastLat = 43.2 + (lon - 3.0) * 0.12;              // Southern Gaul
            else if (lon < 19.5) europeCoastLat = 45.4 - smoothstep(13.5, 19.5, lon) * 3.8; // Northern Adriatic -> Dalmatia
            else if (lon < 27.0) europeCoastLat = 40.8;                                  // Northern Aegean / Thrace
            else europeCoastLat = 41.2;                                                  // Black Sea / Bosporus

            if (lat > europeCoastLat - 1.5) {
                h = std::max(h, -900.0 + smoothstep(europeCoastLat - 1.2, europeCoastLat + 1.0, lat) * 1450.0);
            }

            // North Africa & Levant coastline
            double africaCoastLat = 35.5;
            if (lon < 0.0) africaCoastLat = 35.6;                                        // Morocco / Atlas
            else if (lon < 11.2) africaCoastLat = 36.8 - smoothstep(8.0, 11.2, lon) * 0.4; // Algeria / Tunisia (Carthage)
            else if (lon < 19.5) africaCoastLat = 32.5;                                  // Gulf of Sidra / Libya
            else if (lon < 25.0) africaCoastLat = 32.6;                                  // Cyrenaica
            else if (lon < 33.5) africaCoastLat = 31.2;                                  // Egypt / Alexandria
            else africaCoastLat = 31.0;

            if (lat < africaCoastLat + 1.5) {
                h = std::max(h, -900.0 + smoothstep(africaCoastLat + 1.1, africaCoastLat - 0.9, lat) * 1350.0);
            }

            // Levant & Syria (east of 34.8E)
            if (lon > 33.2 && lat < 37.5) {
                h = std::max(h, -900.0 + smoothstep(34.1, 35.5, lon) * 1550.0);
            }

            // Anatolia (Asia Minor)
            h += gaussBlob(lat, lon, 39.2, 32.5, 2.7, 6.2, 2200.0);

            // Italian Peninsula ("the boot" from Po Valley -> Rome -> Pompeii -> Calabria)
            h += ridgeSeg(lat, lon, 44.5, 10.5, 41.5, 13.8, 1.45, 1900.0);
            h += ridgeSeg(lat, lon, 41.5, 13.8, 38.4, 16.0, 1.15, 1650.0);
            h += ridgeSeg(lat, lon, 41.2, 15.8, 40.0, 18.3, 0.85, 1250.0); // Apulia heel

            // Sicily, Sardinia, Corsica
            h += gaussBlob(lat, lon, 37.5, 14.2, 0.95, 1.55, 1650.0); // Sicily (Syracuse)
            h += gaussBlob(lat, lon, 40.0, 9.0, 1.25, 0.75, 1500.0);  // Sardinia
            h += gaussBlob(lat, lon, 42.1, 9.1, 0.75, 0.45, 1500.0);  // Corsica

            // Greece, Peloponnese, Crete, Cyprus
            h += ridgeSeg(lat, lon, 41.0, 21.0, 38.0, 23.6, 1.45, 1850.0); // Mainland Greece (Athens)
            h += gaussBlob(lat, lon, 37.4, 22.3, 0.9, 1.0, 1450.0);        // Peloponnese
            h += gaussBlob(lat, lon, 35.2, 24.9, 0.45, 1.45, 1450.0);      // Crete
            h += gaussBlob(lat, lon, 35.0, 33.2, 0.45, 0.95, 1350.0);      // Cyprus

            // Carve Bosporus & Sea of Marmara + Black Sea slightly
            if (lon > 27.0 && lat > 41.3) {
                h -= gaussBlob(lat, lon, 43.2, 33.0, 1.8, 4.5, 1900.0);
            }

            // Alpine, Pyrenees, Apennine, Atlas mountain chains
            h += ridgeSeg(lat, lon, 45.8, 6.8, 46.8, 14.5, 1.35, 2400.0);  // Alps
            h += ridgeSeg(lat, lon, 42.8, -1.5, 42.4, 3.0, 0.75, 1400.0);  // Pyrenees
            h += ridgeSeg(lat, lon, 33.0, -7.0, 35.5, 6.0, 1.25, 1400.0);  // Atlas Mountains

            // Clamp & store
            const int16_t meters = static_cast<int16_t>(std::clamp(h, -3500.0, 4200.0));
            dem.elevationMeters[static_cast<size_t>(y) * kDemW + x] = meters;
        }
    }
    setDemGrid(std::move(dem));

    // Coarse climate grid for the Mediterranean slice
    constexpr uint32_t kClimW = 256;
    constexpr uint32_t kClimH = 128;
    EarthClimateGrid clim{};
    clim.width = kClimW;
    clim.height = kClimH;
    clim.bounds = medBounds;
    clim.temperature.resize(static_cast<size_t>(kClimW) * kClimH);
    clim.moisture.resize(static_cast<size_t>(kClimW) * kClimH);

    for (uint32_t y = 0; y < kClimH; ++y) {
        const double v = static_cast<double>(y) / static_cast<double>(kClimH - 1);
        const double lat = medBounds.maxLatDeg - v * (medBounds.maxLatDeg - medBounds.minLatDeg);
        for (uint32_t x = 0; x < kClimW; ++x) {
            const double u = static_cast<double>(x) / static_cast<double>(kClimW - 1);
            const double lon = medBounds.minLonDeg + u * (medBounds.maxLonDeg - medBounds.minLonDeg);

            // Warmer in the south (Sahara/Egypt), cooler in the north (Alps/Gaul)
            const double temp01 = std::clamp(0.88 - (lat - 28.0) * 0.026, 0.22, 0.92);
            // Dry Sahara south of 33N, lush temperate Europe north of 41N, green Nile corridor near 31E
            double moist01 = std::clamp(0.14 + (lat - 29.0) * 0.036, 0.10, 0.78);
            if (lon > 29.5 && lon < 32.5 && lat < 32.0) {
                moist01 = std::max(moist01, 0.62); // Nile Delta & valley oasis
            }
            clim.temperature[static_cast<size_t>(y) * kClimW + x] = static_cast<uint8_t>(temp01 * 255.0);
            clim.moisture[static_cast<size_t>(y) * kClimW + x] = static_cast<uint8_t>(moist01 * 255.0);
        }
    }
    setClimateGrid(std::move(clim));

    // Major Mediterranean rivers
    clearRivers();
    addMajorRiver(MajorRiver{"tiber", "Tiber", 1.3f, {
        {43.7, 12.1}, {42.8, 12.4}, {41.9028, 12.4964}, {41.73, 12.24}
    }});
    addMajorRiver(MajorRiver{"po", "Padus (Po)", 1.8f, {
        {44.7, 7.3}, {45.1, 9.2}, {45.0, 11.2}, {44.95, 12.5}
    }});
    addMajorRiver(MajorRiver{"rhone", "Rhodanus (Rhone)", 1.7f, {
        {46.2, 6.1}, {45.7, 4.8}, {44.5, 4.7}, {43.35, 4.85}
    }});
    addMajorRiver(MajorRiver{"nile", "Nilus (Nile)", 2.6f, {
        {28.0, 30.8}, {29.5, 31.2}, {30.1, 31.25}, {31.3, 30.4}
    }});
}

} // namespace increation
