#ifndef INCREATION_CHRONO_TIMELINE_HPP
#define INCREATION_CHRONO_TIMELINE_HPP

#include "increation/geo_types.hpp"

#include <cstdint>
#include <optional>
#include <string>

namespace increation {

/**
 * Epistemic precision of a point along Increation's unified timeline.
 * Allows primordial Creation phases and undated prehistory to coexist
 * seamlessly with approximate Bronze Age dates and anchored BCE/CE years.
 */
enum class DatePrecision : uint8_t {
    Primordial  = 0, // Undated Genesis Creation days & Pangaea/Eden
    UnknownSpan = 1, // Unanchored transitional prehistory ("~ ? ~")
    Approximate = 2, // Floating ancient dates with uncertainty ("c. 2100 BCE")
    Anchored    = 3  // Synchronized calendar dates (853 BCE Battle of Qarqar onward)
};

enum class ChronoPhase : uint8_t {
    CreationDay1       = 0,
    CreationDay2       = 1,
    CreationDay3       = 2,
    CreationDay4       = 3,
    CreationDay5       = 4,
    CreationDay6       = 5,
    EdenPangaea        = 6,
    PangaeaBreakup     = 7,
    UnknownPrehistory  = 8,
    ApproximateHistory = 9,
    AnchoredHistory    = 10
};

/**
 * Continuous GPU/terrain modulation state evaluated from any ChronoPoint.
 * Drives both GlobePass (space/starfield, Creation Days 1-6, Pangaea -> Modern
 * tectonic plate warp) and TileTerrainPass (procedural close-up land emergence,
 * barren-to-lush flora bloom, sea level, and paleo-climate).
 */
struct GenesisRenderState {
    float lightFactor{1.0f};      // 0 = primordial darkness (Day 1 start), 1 = full light
    float skyClear{1.0f};         // 0 = dense waters-above mist (Day 1-2), 1 = clear expanse
    float landEmergence{1.0f};    // 0 = unified global ocean, 1 = full dry landmass
    float floraFactor{1.0f};      // 0 = barren rock/sand, 1 = full biome vegetation
    float celestialFactor{1.0f};  // 0 = pre-Day 4 (stars/solar brilliance veiled), 1 = full cosmos
    float tectonicProgress{1.0f}; // 0 = Pangaea supercontinent, 1 = modern continental layout
    float seaLevelOffsetM{0.0f};  // Meters relative to modern sea level
    float moistureBias{0.0f};     // Global moisture shift
    float tempBias{0.0f};         // Global temperature shift
};

/**
 * Evaluated snapshot of a single point on the hybrid ordinal + calendar axis.
 */
struct ChronoPoint {
    double orderKey{0.0};
    ChronoPhase phase{ChronoPhase::AnchoredHistory};
    DatePrecision precision{DatePrecision::Anchored};
    std::optional<HistoricalYear> calendarYear{};
    uint16_t uncertaintyYears{0};
    std::string badgeText;
    std::string eraSubtitle;
    GenesisRenderState renderState{};

    [[nodiscard]] bool isPrimordial() const noexcept {
        return precision == DatePrecision::Primordial || precision == DatePrecision::UnknownSpan;
    }
};

/**
 * Hybrid Ordinal + Calendar Timeline Mapping:
 *   [   0,  600) : Genesis Creation Days 1..6 (100 units per day, undated)
 *   [ 600,  750) : Eden & Unified Landmass (Pangaea, tectonicProgress = 0)
 *   [ 750,  950) : Continental Breakup (Pangaea -> Modern Earth, tectonicProgress 0 -> 1)
 *   [ 950, 1000) : Unknown Prehistoric Horizon ("~ ? ~" bridging to recorded dates)
 *   [1000, ... ) : Calendar Years starting at 3000 BCE (1 unit = 1 year):
 *                  - 3000 BCE .. 854 BCE : Approximate ("c. 2100 BCE")
 *                  -  853 BCE onward     : Anchored (Battle of Qarqar synchronism)
 */
namespace ChronoTimeline {

inline constexpr double kOrderMin           = 0.0;
inline constexpr double kOrderDay1Start     = 0.0;
inline constexpr double kOrderDay2Start     = 100.0;
inline constexpr double kOrderDay3Start     = 200.0;
inline constexpr double kOrderDay4Start     = 300.0;
inline constexpr double kOrderDay5Start     = 400.0;
inline constexpr double kOrderDay6Start     = 500.0;
inline constexpr double kOrderEdenStart     = 600.0;
inline constexpr double kOrderBreakupStart  = 750.0;
inline constexpr double kOrderUnknownStart  = 950.0;
inline constexpr double kOrderCalendarStart = 1000.0;

inline constexpr HistoricalYear kCalendarFloorYear   = -3000;
inline constexpr HistoricalYear kAnchoredHistoryYear = -853; // Battle of Qarqar
inline constexpr HistoricalYear kCalendarMaxYear     = 2026;

[[nodiscard]] double orderKeyFromYear(HistoricalYear year) noexcept;
[[nodiscard]] double orderKeyMax() noexcept;
[[nodiscard]] std::optional<HistoricalYear> yearFromOrderKey(double orderKey) noexcept;
[[nodiscard]] ChronoPoint evaluate(double orderKey) noexcept;
[[nodiscard]] std::string formatCalendarYear(HistoricalYear year, DatePrecision precision = DatePrecision::Anchored);

} // namespace ChronoTimeline

} // namespace increation

#endif // INCREATION_CHRONO_TIMELINE_HPP
