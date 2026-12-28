#ifndef INCREATION_SESSION_HPP
#define INCREATION_SESSION_HPP

#include "increation/earth_atlas.hpp"
#include "increation/history_chronicle.hpp"
#include "eatscharted/chart_world.hpp"
#include "eatscharted/script_bindings.hpp"
#include <string>
#include <unordered_map>
#include <vector>

namespace increation {

struct RoutedTradeSegment {
    Vec2f p0{};
    Vec2f p1{};
    float arcStart{0.0f};
    bool isMaritime{false};
    bool isRoyalHighway{true};
};

struct TimelineZoomRange {
    const char* label;
    const char* shortLabel;
    HistoricalYear minYear;
    HistoricalYear maxYear;
    HistoricalYear defaultJumpYear;
};

struct TimelineBarLayout {
    float barX{0.0f};
    float barY{0.0f};
    float barW{0.0f};
    float barH{0.0f};
    float trackX0{0.0f};
    float trackX1{0.0f};
    float trackY{0.0f};
    float tabY{0.0f};
    float tabH{20.0f};
};

struct DayNightSliderLayout {
    float panelX{0.0f};
    float panelY{0.0f};
    float panelW{0.0f};
    float panelH{0.0f};
    float trackX0{0.0f};
    float trackX1{0.0f};
    float trackY{0.0f};
};

struct ChronicleCardState {
    bool visible{false};
    std::string title;
    std::string subtitle;
    std::string badge;        // e.g. "1 Kings 6-8" or "WORLDWIDE"
    std::string body;
    std::string secondary;    // Active empire or related journey
    std::string poiId;
};

struct HoverTooltipState {
    bool visible{false};
    float screenX{0.0f};
    float screenY{0.0f};
    std::string title;
    std::string subtitle;
    std::string badge;
};

/**
 * Coordinates EarthAtlas + HistoryChronicle with Eatscharted's ChartWorld and Eatscript VM.
 */
class IncreationSession {
public:
    IncreationSession() = default;

    void bindToWorld(eatscharted::ChartWorld& world);
    void registerScriptBindings(eatscharted::ChartScriptEngine& scriptEngine, eatscharted::ChartWorld& world);

    void configureRegion(const std::string& name,
                         const GeoBounds& bounds,
                         float worldWidth,
                         float worldHeight,
                         uint32_t seed);

    bool loadChronicle(const std::string& filePath, std::string* outError = nullptr);
    bool loadDem(const std::string& filePath, eatscharted::ChartWorld& world, std::string* outError = nullptr);
    bool loadClimate(const std::string& filePath, eatscharted::ChartWorld& world, std::string* outError = nullptr);
    bool loadRivers(const std::string& filePath, eatscharted::ChartWorld& world, std::string* outError = nullptr);
    bool setYear(HistoricalYear year, eatscharted::ChartWorld& world, bool announceBanner = false, bool forceRebuild = false);
    bool stepYear(int32_t deltaYears, eatscharted::ChartWorld& world);
    void setHeroLatLon(LatLon geo, eatscharted::ChartWorld& world);
    bool enforceWorldBoundsAndWrap(eatscharted::ChartWorld& world);
    bool fastTravelToPoiIndex(size_t index, eatscharted::ChartWorld& world);
    bool fastTravelToPoiId(const std::string& poiId, eatscharted::ChartWorld& world);
    bool jumpToEvent(const HistoricalEvent& ev, eatscharted::ChartWorld& world);
    bool jumpToJourney(const TradeRouteEdge& route, eatscharted::ChartWorld& world);
    [[nodiscard]] std::vector<ResolvedPoi> searchActivePois(const std::string& query) const;
    void renderTimelineHud(eatsbits::ui::BatchRenderer2D& overlay, float vpW, float vpH, int activeLod = 0, float timeOfDay = 0.42f) const;

    [[nodiscard]] static DayNightSliderLayout computeDayNightSliderLayout(float vpW, float vpH) noexcept;
    [[nodiscard]] static bool isPointInDayNightSlider(float x, float y, float vpW, float vpH) noexcept;
    [[nodiscard]] static float timeOfDayFromSliderX(float x, float vpW, float vpH) noexcept;
    void setDayNightSliderInteractionState(bool hovered, bool dragging) noexcept {
        dayNightHovered_ = hovered;
        dayNightDragging_ = dragging;
    }
    void cycleTimeOfDayPreset(eatscharted::ChartWorld& world);

    bool setElevationReliefMode(bool enabled, eatscharted::ChartWorld& world);
    bool toggleElevationReliefMode(eatscharted::ChartWorld& world);
    [[nodiscard]] bool isElevationReliefMode() const noexcept { return elevationReliefMode_; }

    bool setShowRegionalLabelsClose(bool enabled, eatscharted::ChartWorld& world);
    bool toggleRegionalLabelsClose(eatscharted::ChartWorld& world);
    [[nodiscard]] bool showRegionalLabelsClose() const noexcept { return showRegionalLabelsClose_; }

    bool setShowBorders(bool enabled, eatscharted::ChartWorld& world);
    bool toggleBorders(eatscharted::ChartWorld& world);
    [[nodiscard]] bool showBorders() const noexcept { return showBorders_; }

    static constexpr HistoricalYear kTimelineMinYear{-3000};
    static constexpr HistoricalYear kTimelineMaxYear{100};
    static constexpr int kTimelineZoomCount{4};
    [[nodiscard]] static const TimelineZoomRange& timelineZoomRange(int idx) noexcept;

    [[nodiscard]] int timelineZoomIndex() const noexcept { return timelineZoomIdx_; }
    bool setTimelineZoomIndex(int idx, eatscharted::ChartWorld& world, bool jumpIfOutOfRange = true);
    [[nodiscard]] HistoricalYear activeTimelineMinYear() const noexcept { return timelineZoomRange(timelineZoomIdx_).minYear; }
    [[nodiscard]] HistoricalYear activeTimelineMaxYear() const noexcept { return timelineZoomRange(timelineZoomIdx_).maxYear; }

    [[nodiscard]] static TimelineBarLayout computeTimelineLayout(float vpW, float vpH) noexcept;
    [[nodiscard]] static bool isPointInTimelineBar(float x, float y, float vpW, float vpH) noexcept;
    [[nodiscard]] int hitTestTimelineZoomTab(float x, float y, float vpW, float vpH) const noexcept;
    [[nodiscard]] HistoricalYear yearFromTimelineX(float x, float vpW, float vpH) const noexcept;
    void setTimelineInteractionState(bool hovered, bool dragging) noexcept {
        timelineHovered_ = hovered;
        timelineDragging_ = dragging;
    }

    // Click-to-Inspect Chronicle Card
    void inspectPoiId(const std::string& poiId);
    void inspectEvent(const HistoricalEvent& ev);
    void inspectJourney(const TradeRouteEdge& route);
    void inspectNearestPoiToHero(const eatscharted::ChartWorld& world);
    bool tryInspectMapClick(float mx, float my, float vpW, float vpH, const eatscharted::ChartWorld& world);
    void updateMapHover(float mx, float my, float vpW, float vpH, const eatscharted::ChartWorld& world);
    void clearMapHover() noexcept { hoverTooltip_.visible = false; }
    bool fastTravelToMapClick(float mx, float my, float vpW, float vpH, eatscharted::ChartWorld& world);
    bool handleChronicleCardClick(float mx, float my, float vpW, float vpH) noexcept;
    void clearInspection() noexcept { card_.visible = false; }
    [[nodiscard]] bool isInspectionVisible() const noexcept { return card_.visible; }

    [[nodiscard]] HistoricalYear currentYear() const noexcept { return currentYear_; }
    [[nodiscard]] const EarthAtlas& atlas() const noexcept { return atlas_; }
    [[nodiscard]] const HistoryChronicle& chronicle() const noexcept { return chronicle_; }
    [[nodiscard]] const WorldEpochSnapshot& snapshot() const noexcept { return activeSnapshot_; }

    [[nodiscard]] static std::string formatYear(HistoricalYear year);

private:
    struct CachedEmpireOverlay {
        uint32_t packedRgb{0};
        float minX{1e30f}, maxX{-1e30f}, minZ{1e30f}, maxZ{-1e30f};
        bool ccwWinding{true};
        std::vector<Vec2f> poly;
    };

    struct CachedRiverBanner {
        std::string text;
        eatscharted::Vec2f p0{0.0f, 0.0f};
        eatscharted::Vec2f p1{0.0f, 0.0f};
        eatscharted::Vec2f p2{0.0f, 0.0f};
        float letterSize{1.5f};
        float minX{1e30f}, maxX{-1e30f}, minZ{1e30f}, maxZ{-1e30f};
    };

    void rebuildTradeSegments();
    void rebuildEmpireOverlays();
    void rebuildRiverBanners();
    void rebuildWorldCustomOverlays(eatscharted::ChartWorld& world);
    void emitEmpireOverlaysToChunk(std::vector<eatscharted::ChartVertex>& outVerts,
                                   float minX, float maxX, float minZ, float maxZ) const;
    [[nodiscard]] eatscharted::ChartFieldSample sampleChartField(float wx, float wz) const noexcept;

    EarthAtlas atlas_;
    HistoryChronicle chronicle_;
    HistoricalYear currentYear_{117};
    WorldEpochSnapshot activeSnapshot_;
    bool hasEvaluatedYear_{false};
    std::vector<RoutedTradeSegment> tradeSegments_;
    std::vector<CachedEmpireOverlay> empireOverlays_;
    std::vector<CachedRiverBanner> riverBanners_;
    float tradeMinX_{1e30f}, tradeMaxX_{-1e30f}, tradeMinZ_{1e30f}, tradeMaxZ_{-1e30f};
    std::unordered_map<std::string, std::vector<Vec2f>> routePathCache_;
    std::string regionName_{"Full Earth"};
    int timelineZoomIdx_{0};
    bool timelineHovered_{false};
    bool timelineDragging_{false};
    bool dayNightHovered_{false};
    bool dayNightDragging_{false};
    bool elevationReliefMode_{true};
    bool showRegionalLabelsClose_{false};
    bool showBorders_{true};
    ChronicleCardState card_{};
    HoverTooltipState hoverTooltip_{};
};

} // namespace increation

#endif // INCREATION_SESSION_HPP
