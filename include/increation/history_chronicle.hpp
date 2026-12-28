#ifndef INCREATION_HISTORY_CHRONICLE_HPP
#define INCREATION_HISTORY_CHRONICLE_HPP

#include "increation/geo_types.hpp"
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace increation {

/**
 * A single state transition in the lifespan of a historical POI.
 * Keyframes are sorted chronologically by `year`.
 */
struct PoiKeyframe {
    HistoricalYear year{0};
    std::string name;
    std::string subtitle;
    SettlementTier tier{SettlementTier::Hamlet};
    CultureStyle culture{CultureStyle::None};
    WonderId wonder{WonderId::None};
    std::string scriptureRef;
    std::string historicalNote;
};

/**
 * Event-sourced historical location (city, fortress, wonder, battle site).
 */
struct HistoricalPoi {
    std::string id;
    LatLon location{};
    uint32_t seed{0};
    std::vector<PoiKeyframe> keyframes; // Sorted ascending by year

    /** Returns the active keyframe at `year`, or std::nullopt if not yet active/founded. */
    [[nodiscard]] std::optional<PoiKeyframe> evaluateAt(HistoricalYear year) const;
};

/**
 * Temporal connectivity edge between two POIs.
 * Actual road/sea splines are routed procedurally via A* over EarthAtlas.
 */
struct TradeRouteEdge {
    std::string id;
    std::string name;
    std::string fromPoiId;
    std::string toPoiId;
    std::vector<std::string> waypointPoiIds; // Optional multi-stop chain (e.g. Abraham, Exodus, Paul)
    HistoricalYear startYear{0};
    HistoricalYear endYear{9999};
    bool isMaritime{false};
    bool isRoyalHighway{true};
    bool isJourney{false};
    std::string scriptureRef;
    std::string historicalNote;

    [[nodiscard]] bool isActiveAt(HistoricalYear year) const noexcept {
        return year >= startYear && year <= endYear;
    }
};

/**
 * Timestamped Biblical or contemporaneous worldwide historical event.
 * Anchors timeline inspection cards, Command Palette jumps, and global context ticker.
 */
struct HistoricalEvent {
    std::string id;
    HistoricalYear year{0};
    HistoricalYear endYear{0}; // If <= year, treated as a point-in-time event
    std::string title;
    std::string region;
    LatLon location{};
    std::string poiId;
    std::string scriptureRef;
    std::string summary;
    bool isWorldwide{false};

    [[nodiscard]] bool isActiveNear(HistoricalYear y, int32_t windowYears = 30) const noexcept {
        const HistoricalYear spanEnd = (endYear > year) ? endYear : (year + windowYears);
        return y >= (year - 5) && y <= spanEnd;
    }
};

/**
 * Coarse polygonal or Voronoi-anchored realm/empire overlay.
 * Drives parchment watercolor tint, dashed borders, and curved calligraphic banners.
 */
struct EmpireTerritory {
    std::string id;
    std::string displayName;
    HistoricalYear startYear{0};
    HistoricalYear endYear{9999};
    CultureStyle defaultCulture{CultureStyle::None};
    uint32_t bannerColorRGBA{0x8B2E2EFFu};
    LatLon bannerAnchor{};
    std::vector<LatLon> boundaryPolygon; // Coarse 10-40 vertex outline

    [[nodiscard]] bool isActiveAt(HistoricalYear year) const noexcept {
        return year >= startYear && year <= endYear;
    }
};

enum class TerrainMutationOp : uint8_t {
    CarveCanal     = 0, // Suez, Panama, Grand Canal
    VolcanicBlight = 1, // Pompeii 79 CE, Thera
    LandReclaim    = 2, // Zuiderzee / polders
    FloodBasin     = 3  // Dam reservoirs / historic floods
};

/**
 * Era-gated physical mutation layered atop EarthAtlas (matches WORLD_MUTATION_BLUEPRINT).
 */
struct HistoricalTerrainMutation {
    std::string id;
    std::string description;
    HistoricalYear triggerYear{0};
    TerrainMutationOp op{TerrainMutationOp::VolcanicBlight};
    LatLon center{};
    float radiusKm{15.0f};

    [[nodiscard]] bool isActiveAt(HistoricalYear year) const noexcept {
        return year >= triggerYear;
    }
};

/**
 * Resolved snapshot for a specific HistoricalYear, ready to feed Eatscharted's
 * standee renderer, road router, and calligraphic banner layout.
 */
struct ResolvedPoi {
    std::string id;
    LatLon location{};
    Vec2f worldPos{};
    uint32_t seed{0};
    PoiKeyframe state;
};

struct WorldEpochSnapshot {
    HistoricalYear year{0};
    std::vector<ResolvedPoi> activePois;
    std::vector<TradeRouteEdge> activeRoutes;
    std::vector<EmpireTerritory> activeEmpires;
    std::vector<HistoricalTerrainMutation> activeMutations;
    std::vector<HistoricalEvent> activeEvents;
};

/**
 * Holds the entire event-sourced historical database and resolves live snapshots
 * for any HistoricalYear in O(N) time without loading separate era maps.
 */
class HistoryChronicle {
public:
    HistoryChronicle() = default;

    void clear();
    void addPoi(HistoricalPoi poi);
    void addRoute(TradeRouteEdge route);
    void addEmpire(EmpireTerritory empire);
    void addMutation(HistoricalTerrainMutation mutation);
    void addEvent(HistoricalEvent ev);

    /** Loads POIs, trade routes, empires, terrain mutations, and events from a chronicle JSON file. */
    bool loadFromJsonFile(const std::string& filePath, std::string* outError = nullptr);

    [[nodiscard]] WorldEpochSnapshot evaluateAtYear(HistoricalYear year,
                                                    const MapProjection& projection) const;

    [[nodiscard]] const HistoricalPoi* findPoiById(const std::string& id) const noexcept;
    [[nodiscard]] const std::vector<HistoricalPoi>& pois() const noexcept { return pois_; }
    [[nodiscard]] const std::vector<TradeRouteEdge>& routes() const noexcept { return routes_; }
    [[nodiscard]] const std::vector<HistoricalEvent>& events() const noexcept { return events_; }

    [[nodiscard]] size_t poiCount() const noexcept { return pois_.size(); }
    [[nodiscard]] size_t routeCount() const noexcept { return routes_.size(); }
    [[nodiscard]] size_t empireCount() const noexcept { return empires_.size(); }
    [[nodiscard]] size_t eventCount() const noexcept { return events_.size(); }

private:
    std::vector<HistoricalPoi> pois_;
    std::vector<TradeRouteEdge> routes_;
    std::vector<EmpireTerritory> empires_;
    std::vector<HistoricalTerrainMutation> mutations_;
    std::vector<HistoricalEvent> events_;
};

} // namespace increation

#endif // INCREATION_HISTORY_CHRONICLE_HPP
