#ifndef INCREATION_EARTH_ATLAS_HPP
#define INCREATION_EARTH_ATLAS_HPP

#include "increation/geo_types.hpp"
#include <cstdint>
#include <string>
#include <vector>

namespace increation {

/**
 * Layer 1: Compact 16-bit signed elevation & bathymetry raster (meters relative to modern sea level).
 * Full Earth at 4096x2048 fits in ~16 MB uncompressed (~4-8 MB compressed).
 */
struct EarthDemGrid {
    uint32_t width{0};
    uint32_t height{0};
    GeoBounds bounds{};
    std::vector<int16_t> elevationMeters; // Row-major, North-to-South, West-to-East

    [[nodiscard]] bool valid() const noexcept {
        return width > 0 && height > 0 &&
               elevationMeters.size() == static_cast<size_t>(width) * static_cast<size_t>(height);
    }

    /** Bilinearly samples elevation in meters at (lat, lon). */
    [[nodiscard]] float sampleMeters(LatLon geo) const noexcept;

    /** Loads a compact INCRDEM1 16-bit signed elevation/bathymetry binary pack. */
    bool loadFromFile(const std::string& filePath, std::string* outError = nullptr);
};

/**
 * Layer 2A: Coarse climate raster (e.g., 1024x512) storing normalized temperature & moisture.
 */
struct EarthClimateGrid {
    uint32_t width{0};
    uint32_t height{0};
    GeoBounds bounds{};
    std::vector<uint8_t> temperature; // 0 = polar (-30C), 255 = equatorial (+40C)
    std::vector<uint8_t> moisture;    // 0 = hyper-arid desert, 255 = rainforest/wetland

    [[nodiscard]] bool valid() const noexcept {
        const size_t n = static_cast<size_t>(width) * static_cast<size_t>(height);
        return width > 0 && height > 0 && temperature.size() == n && moisture.size() == n;
    }

    [[nodiscard]] float sampleTemperature(LatLon geo) const noexcept;
    [[nodiscard]] float sampleMoisture(LatLon geo) const noexcept;

    /** Loads a compact INCRCLM1 2-channel climate (temperature, moisture) binary pack. */
    bool loadFromFile(const std::string& filePath, std::string* outError = nullptr);
};

/**
 * Paleo-climate & sea-level epoch adjustments (zero extra map files required).
 */
struct ClimateEpochModel {
    /** Returns global sea level offset in meters relative to modern sea level (e.g., -120m at -18000). */
    [[nodiscard]] float seaLevelOffsetMeters(HistoricalYear year) const noexcept;

    /** Returns regional moisture delta (e.g., +0.35 in the Sahara during the African Humid Period). */
    [[nodiscard]] float moistureDelta(LatLon geo, HistoricalYear year) const noexcept;

    /** Returns regional temperature delta (e.g., Little Ice Age, Holocene Optimum). */
    [[nodiscard]] float temperatureDelta(LatLon geo, HistoricalYear year) const noexcept;
};

/**
 * Layer 2B: Major named river polyline (Natural Earth 1:50m / 1:110m scale).
 */
struct MajorRiver {
    std::string id;
    std::string displayName;
    float baseWidthMeters{1.5f};
    std::vector<LatLon> waypoints;
};

/**
 * Per-point evaluation output mirroring Eatscharted's ChartFieldSample.
 */
struct EarthFieldSample {
    float elevation{0.0f};      // Tabletop height (>0 land, <=0 sea)
    float elevationMeters{0.0f};// Real-world elevation in meters relative to epoch sea level
    float sdfCoast{0.0f};       // Approximate signed distance to coastline
    float sdfRiver{1000.0f};    // Distance to nearest major river spline
    float riverWidth{0.0f};     // Local river half-width
    float temperature01{0.5f};  // Climate temperature [0..1] (0 = polar, 1 = equatorial)
    float moisture01{0.5f};     // Climate moisture [0..1] for aridity-aware shading & flora
    BiomeId biome{BiomeId::OceanDeep};
};

struct HistoricalTerrainMutation;

/**
 * Real-world counterpart to Eatscharted's VoronoiAtlas.
 * Combines compact macro Earth data with deterministic fractal micro-detail.
 */
class EarthAtlas {
public:
    EarthAtlas() = default;

    void setProjection(const MapProjection& proj) noexcept { projection_ = proj; rebuildRiverCache(); }
    [[nodiscard]] const MapProjection& projection() const noexcept { return projection_; }

    void setSeed(uint32_t seed) noexcept { detailSeed_ = seed; }
    [[nodiscard]] uint32_t seed() const noexcept { return detailSeed_; }

    void setDemGrid(EarthDemGrid dem) { dem_ = std::move(dem); }
    void setClimateGrid(EarthClimateGrid climate) { climate_ = std::move(climate); }
    void addMajorRiver(MajorRiver river) { rivers_.push_back(std::move(river)); rebuildRiverCache(); }
    void clearRivers() { rivers_.clear(); cachedRivers_.clear(); }
    [[nodiscard]] const std::vector<MajorRiver>& rivers() const noexcept { return rivers_; }

    /** Loads compact binary Earth data packs (.dem16, .clim, .rivers). */
    bool loadDemFromFile(const std::string& filePath, std::string* outError = nullptr);
    bool loadClimateFromFile(const std::string& filePath, std::string* outError = nullptr);
    bool loadRiversFromFile(const std::string& filePath, std::string* outError = nullptr);

    /** Populates a recognizable synthetic Mediterranean basin DEM, climate grid, and major rivers. */
    void loadMediterraneanFallback();

    /**
     * Evaluates continuous cartographic terrain at tabletop coordinate worldXZ
     * for a given historical year (applying sea-level & paleo-climate shifts,
     * active terrain mutations, major rivers, and deterministic fractal micro-detail).
     */
    [[nodiscard]] EarthFieldSample sampleAt(
        Vec2f worldXZ,
        HistoricalYear year,
        const std::vector<HistoricalTerrainMutation>* activeMutations = nullptr) const noexcept;

    /** Classifies BiomeId from elevation (above epoch sea level), temperature, and moisture. */
    [[nodiscard]] static BiomeId classifyBiome(float relElevMeters,
                                               float temperature01,
                                               float moisture01) noexcept;

    [[nodiscard]] const ClimateEpochModel& epochModel() const noexcept { return epochModel_; }

private:
    struct CachedRiverWorld {
        float baseWidthMeters{1.5f};
        float minX{0.0f};
        float maxX{0.0f};
        float minZ{0.0f};
        float maxZ{0.0f};
        std::vector<Vec2f> pts;
    };

    void rebuildRiverCache();

    MapProjection projection_{MapProjection::makeFullEarth()};
    uint32_t detailSeed_{2026u};
    EarthDemGrid dem_{};
    EarthClimateGrid climate_{};
    ClimateEpochModel epochModel_{};
    std::vector<MajorRiver> rivers_;
    std::vector<CachedRiverWorld> cachedRivers_;

    [[nodiscard]] float fractalDetailMeters(Vec2f worldXZ) const noexcept;
    [[nodiscard]] float ridgedMountainDetailMeters(Vec2f worldXZ, float baseMeters) const noexcept;
};

} // namespace increation

#endif // INCREATION_EARTH_ATLAS_HPP
