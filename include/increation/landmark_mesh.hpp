#ifndef INCREATION_LANDMARK_MESH_HPP
#define INCREATION_LANDMARK_MESH_HPP

#include "increation/history_chronicle.hpp"
#include "eatscharted/chart_types.hpp"

#include <cstdint>
#include <functional>
#include <utility>
#include <vector>

namespace increation {

struct PoiClearanceZone {
    float x{0.0f};
    float z{0.0f};
    float radius{5.0f};
};

struct NatureContextSample {
    eatscharted::ChartFieldSample chart{};
    LatLon geo{};
    float elevationMeters{0.0f};
    float temperature01{0.5f}; // 0 = polar, 1 = equatorial
    float moisture01{0.5f};    // 0 = hyper-arid desert, 1 = rainforest/wetland
};

/**
 * Returns the approximate tabletop footprint (width, depth) in meters for a POI
 * at base scale (LOD 0), used for label de-confliction and chunk culling.
 */
[[nodiscard]] std::pair<float, float> landmarkBaseFootprint(const PoiKeyframe& kf) noexcept;

/**
 * Emits a flat-shaded, low-poly 3D architectural miniature for a historical POI
 * (either a bespoke Hero Wonder or a combinatorial CultureStyle x SettlementTier kit)
 * directly into `outVerts` using `eatscharted::ChartFlags::IsLandmarkMesh`.
 *
 * @param outVerts   Target chunk vertex buffer (merged into worldVerts).
 * @param kf         Active historical keyframe (tier, culture, wonder).
 * @param worldX     World X coordinate of the landmark center.
 * @param baseY      Terrain elevation at (worldX, worldZ).
 * @param worldZ     World Z coordinate of the landmark center.
 * @param scale      Uniform scale multiplier (incorporates LOD zoom scaling).
 * @param seed       Deterministic per-POI hash for organic layout variation.
 * @param simplified True at macro/continental LODs to emit leaner silhouettes.
 */
void emitPoiLandmarkMesh(std::vector<eatscharted::ChartVertex>& outVerts,
                         const PoiKeyframe& kf,
                         float worldX,
                         float baseY,
                         float worldZ,
                         float scale,
                         uint32_t seed,
                         bool simplified = false);

/**
 * Emits climate- and region-native flat-shaded low-poly 3D nature miniatures
 * (Mediterranean cypress/olive/stone pine, Cedars of Lebanon, river-oasis date palms,
 * savanna acacias, tropical rainforest canopies, East Asian bamboo, temperate oaks,
 * boreal spruce, and faceted coastal/mountain rocks) for a tabletop LOD-0 chunk.
 * Strictly suppresses trees in hyper-arid deserts, polar/alpine treelines, roads,
 * rivers, and active POI clearance zones.
 */
void emitChunkNatureMeshes(
    std::vector<eatscharted::ChartVertex>& outVerts,
    const std::function<NatureContextSample(float, float)>& sampleContext,
    const std::vector<PoiClearanceZone>& clearanceZones,
    float minX,
    float maxX,
    float minZ,
    float maxZ,
    uint32_t worldSeed);

} // namespace increation

#endif // INCREATION_LANDMARK_MESH_HPP
