#pragma once

#include "increation/chrono_timeline.hpp"
#include "increation/history_chronicle.hpp"
#include "core/timeline.hpp"
#include "render/globe_pass.hpp"
#include "render/overlay_pass.hpp"
#include "render/terrain_pass.hpp"
#include "render/tile_terrain_pass.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace increation {

struct EraZoomRange {
    const char* label;
    const char* shortLabel;
    double minOrderKey;
    double maxOrderKey;
    double defaultOrderKey;
};

struct SearchHit {
    enum class Kind { City, Event, Journey, Era, DirectYear, ChronoMilestone };
    Kind kind = Kind::City;
    std::string id;
    std::string title;
    std::string subtitle;
    std::string category;
    double lat = 31.7767;
    double lon = 35.2345;
    double targetAltM = 280000.0;
    HistoricalYear targetYear = -960;
    double targetOrderKey = 0.0;
    bool hasYear = false;
    bool hasOrderKey = false;
    bool hasLocation = false;
    int score = 0;
};

struct TimelineBarGeom {
    float barX = 0.0f;
    float barY = 0.0f;
    float barW = 0.0f;
    float barH = 0.0f;
    float trackX0 = 0.0f;
    float trackX1 = 0.0f;
    float trackY = 0.0f;
    float tabY = 0.0f;
    float tabH = 24.0f;
};

/**
 * Bridges HistoryChronicle (event-sourced Biblical & worldwide history) into
 * Increation's true-scale WebGPU map renderer (RibbonPass + OverlayPass)
 * and powers interactive timeline scrubbing, click-to-inspect Chronicle Cards,
 * and Ctrl+K fuzzy search.
 */
class ChronicleBridge {
public:
    ChronicleBridge() = default;

    bool loadChronicle(const std::string& jsonPath, std::string* outError = nullptr);
    bool setOrderKey(double orderKey, bool force = false);
    bool stepOrderKey(double deltaOrder);
    bool setYear(HistoricalYear year, bool force = false);
    bool stepYear(int32_t deltaYears);

    // Build dynamic RibbonPass routes (journeys, trade routes, empire borders)
    // and OverlayPass labels (altitude-tiered POIs, empire banners) for currentYear_
    void buildRenderData(std::vector<seas::MapRoute>& outRoutes,
                         std::vector<seas::MapLabel>& outLabels,
                         bool showEmpires = true,
                         bool showRoutes = true,
                         double revealBaseSec = -10.0) const;

    // Click-to-inspect active POIs on screen (works on both globe and streaming/regional terrain)
    bool hitTestPoi(float mx, float my,
                    uint32_t vpW, uint32_t vpH,
                    const seas::TerrainPass* terrain,
                    const seas::TileTerrainPass* tileTerrain,
                    const seas::CameraState& camera,
                    seas::ChronicleCardHud& outCard) const;

    // Populate a Chronicle Card from a specific POI, Event, or Journey
    bool buildCardForPoiId(const std::string& poiId, seas::ChronicleCardHud& outCard) const;
    bool buildCardForEvent(const HistoricalEvent& ev, seas::ChronicleCardHud& outCard) const;
    bool buildCardForJourney(const TradeRouteEdge& route, seas::ChronicleCardHud& outCard) const;

    // Fuzzy search for Ctrl+K Command Palette (cities, events, journeys, eras, direct years)
    std::vector<SearchHit> search(const std::string& query) const;

    // Interactive timeline bar layout & hit testing (matches OverlayPass rendering)
    static constexpr int kEraZoomCount = 5;
    static const EraZoomRange& eraZoomRange(int idx);
    static TimelineBarGeom computeTimelineBarGeom(float vpW, float vpH);
    static bool isPointInTimelineBar(float mx, float my, float vpW, float vpH);
    static int hitTestEraTab(float mx, float my, float vpW, float vpH);
    double orderKeyFromTimelineX(float mx, float vpW, float vpH) const;
    HistoricalYear yearFromTimelineX(float mx, float vpW, float vpH) const;
    float timelineFractionForOrderKey(double orderKey) const;

    int eraZoomIndex() const { return eraZoomIdx_; }
    void setEraZoomIndex(int idx, bool jumpIfOutOfRange = true);

    static std::string formatYear(HistoricalYear year);
    static std::string eraTitleForYear(HistoricalYear year);

    double currentOrderKey() const { return currentOrderKey_; }
    const ChronoPoint& chronoPoint() const { return chronoPoint_; }
    HistoricalYear currentYear() const { return currentYear_; }
    const HistoryChronicle& chronicle() const { return chronicle_; }
    const WorldEpochSnapshot& snapshot() const { return snapshot_; }
    bool isLoaded() const { return loaded_; }

private:
    bool findPoiLatLon(const std::string& poiId, LatLon& outLatLon) const;

    HistoryChronicle chronicle_{};
    WorldEpochSnapshot snapshot_{};
    double currentOrderKey_ = 3040.0; // 960 BCE default
    ChronoPoint chronoPoint_{};
    HistoricalYear currentYear_ = -960;
    int eraZoomIdx_ = 1; // FULL by default
    bool loaded_ = false;
};

} // namespace increation
