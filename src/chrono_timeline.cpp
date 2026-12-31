#include "increation/chrono_timeline.hpp"
#include "increation/earth_atlas.hpp"

#include <algorithm>
#include <cmath>

namespace increation::ChronoTimeline {

namespace {

inline float smoothstep01(float edge0, float edge1, float x) noexcept {
    if (edge1 <= edge0) return (x >= edge1) ? 1.0f : 0.0f;
    const float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

std::string eraSubtitleForCalendarYear(HistoricalYear year) {
    if (year == kAnchoredHistoryYear) return "Anchor: Battle of Qarqar";
    if (year < -2100) return "Early Ancient World";
    if (year < -1800) return "Patriarchal Era";
    if (year < -1400) return "Sojourn & Exodus";
    if (year < -1050) return "Judges & Conquest";
    if (year < -930)  return "United Monarchy";
    if (year < -586)  return "Divided Kingdom";
    if (year < -332)  return "Exile & Persian Return";
    if (year < -63)   return "Hellenistic Era";
    if (year <= 100)  return "1st Century CE";
    if (year <= 500)  return "Late Antiquity";
    if (year <= 1500) return "Medieval World";
    return "Modern World";
}

} // namespace

double orderKeyFromYear(HistoricalYear year) noexcept {
    const HistoricalYear clamped = std::clamp(year, kCalendarFloorYear, kCalendarMaxYear);
    return kOrderCalendarStart + static_cast<double>(clamped - kCalendarFloorYear);
}

double orderKeyMax() noexcept {
    return orderKeyFromYear(kCalendarMaxYear);
}

std::optional<HistoricalYear> yearFromOrderKey(double orderKey) noexcept {
    if (orderKey < kOrderCalendarStart) {
        return std::nullopt;
    }
    const double delta = orderKey - kOrderCalendarStart;
    HistoricalYear y = kCalendarFloorYear + static_cast<HistoricalYear>(std::llround(delta));
    if (y == 0) y = 1;
    return std::clamp(y, kCalendarFloorYear, kCalendarMaxYear);
}

std::string formatCalendarYear(HistoricalYear year, DatePrecision precision) {
    std::string core;
    if (year < 0) {
        core = std::to_string(-year) + " BCE";
    } else if (year == 0) {
        core = "1 BCE";
    } else {
        core = std::to_string(year) + " CE";
    }
    if (precision == DatePrecision::Approximate) {
        return "c. " + core;
    }
    return core;
}

ChronoPoint evaluate(double orderKey) noexcept {
    ChronoPoint pt{};
    const double k = std::clamp(orderKey, kOrderMin, orderKeyMax());
    pt.orderKey = k;

    GenesisRenderState& rs = pt.renderState;

    if (k < kOrderCalendarStart) {
        pt.calendarYear = std::nullopt;

        if (k < kOrderDay2Start) {
            // Day 1: Void -> Light (Genesis 1:1-5)
            const float t = static_cast<float>((k - kOrderDay1Start) / 100.0);
            pt.phase = ChronoPhase::CreationDay1;
            pt.precision = DatePrecision::Primordial;
            pt.badgeText = "DAY 1 — LIGHT";
            pt.eraSubtitle = "Genesis 1:1-5  |  Date Unknown";
            rs.lightFactor = smoothstep01(0.08f, 0.92f, t);
            rs.skyClear = 0.0f;
            rs.landEmergence = 0.0f;
            rs.floraFactor = 0.0f;
            rs.celestialFactor = 0.0f;
            rs.tectonicProgress = 0.0f;
            rs.seaLevelOffsetM = 0.0f;
            rs.moistureBias = 0.25f;
        } else if (k < kOrderDay3Start) {
            // Day 2: Expanse / Waters Above & Below (Genesis 1:6-8)
            const float t = static_cast<float>((k - kOrderDay2Start) / 100.0);
            pt.phase = ChronoPhase::CreationDay2;
            pt.precision = DatePrecision::Primordial;
            pt.badgeText = "DAY 2 — EXPANSE";
            pt.eraSubtitle = "Genesis 1:6-8  |  Date Unknown";
            rs.lightFactor = 1.0f;
            rs.skyClear = smoothstep01(0.05f, 0.95f, t);
            rs.landEmergence = 0.0f;
            rs.floraFactor = 0.0f;
            rs.celestialFactor = 0.0f;
            rs.tectonicProgress = 0.0f;
            rs.seaLevelOffsetM = 0.0f;
            rs.moistureBias = 0.25f;
        } else if (k < kOrderDay4Start) {
            // Day 3: Dry Land Pushes Upward from the Sea (0..0.72) -> Vegetation Blooms (0.56..1.0) (Genesis 1:9-13)
            const float t = static_cast<float>((k - kOrderDay3Start) / 100.0);
            pt.phase = ChronoPhase::CreationDay3;
            pt.precision = DatePrecision::Primordial;
            pt.badgeText = (t < 0.62f) ? "DAY 3 — DRY LAND" : "DAY 3 — FLORA";
            pt.eraSubtitle = "Genesis 1:9-13  |  Date Unknown";
            rs.lightFactor = 1.0f;
            rs.skyClear = 1.0f;
            rs.landEmergence = smoothstep01(0.02f, 0.74f, t);
            rs.floraFactor = smoothstep01(0.56f, 0.98f, t);
            rs.celestialFactor = 0.0f;
            rs.tectonicProgress = 0.0f;
            rs.moistureBias = 0.22f;
            rs.tempBias = 0.05f;
        } else if (k < kOrderDay5Start) {
            // Day 4: Sun, Moon, and Stars (Genesis 1:14-19)
            const float t = static_cast<float>((k - kOrderDay4Start) / 100.0);
            pt.phase = ChronoPhase::CreationDay4;
            pt.precision = DatePrecision::Primordial;
            pt.badgeText = "DAY 4 — LIGHTS";
            pt.eraSubtitle = "Genesis 1:14-19  |  Date Unknown";
            rs.lightFactor = 1.0f;
            rs.skyClear = 1.0f;
            rs.landEmergence = 1.0f;
            rs.floraFactor = 1.0f;
            rs.celestialFactor = smoothstep01(0.04f, 0.96f, t);
            rs.tectonicProgress = 0.0f;
            rs.moistureBias = 0.22f;
            rs.tempBias = 0.05f;
        } else if (k < kOrderDay6Start) {
            // Day 5: Sea & Sky Life (Genesis 1:20-23)
            pt.phase = ChronoPhase::CreationDay5;
            pt.precision = DatePrecision::Primordial;
            pt.badgeText = "DAY 5 — SEAS & SKY";
            pt.eraSubtitle = "Genesis 1:20-23  |  Date Unknown";
            rs.lightFactor = 1.0f;
            rs.skyClear = 1.0f;
            rs.landEmergence = 1.0f;
            rs.floraFactor = 1.0f;
            rs.celestialFactor = 1.0f;
            rs.tectonicProgress = 0.0f;
            rs.moistureBias = 0.22f;
            rs.tempBias = 0.05f;
        } else if (k < kOrderEdenStart) {
            // Day 6: Land Life & Humanity (Genesis 1:24-31)
            pt.phase = ChronoPhase::CreationDay6;
            pt.precision = DatePrecision::Primordial;
            pt.badgeText = "DAY 6 — CREATION";
            pt.eraSubtitle = "Genesis 1:24-31  |  Date Unknown";
            rs.lightFactor = 1.0f;
            rs.skyClear = 1.0f;
            rs.landEmergence = 1.0f;
            rs.floraFactor = 1.0f;
            rs.celestialFactor = 1.0f;
            rs.tectonicProgress = 0.0f;
            rs.moistureBias = 0.22f;
            rs.tempBias = 0.05f;
        } else if (k < kOrderBreakupStart) {
            // Eden & Single Supercontinent (Pangaea)
            pt.phase = ChronoPhase::EdenPangaea;
            pt.precision = DatePrecision::Primordial;
            pt.badgeText = "PANGAEA";
            pt.eraSubtitle = "Unified Landmass  |  Date Unknown";
            rs.lightFactor = 1.0f;
            rs.skyClear = 1.0f;
            rs.landEmergence = 1.0f;
            rs.floraFactor = 1.0f;
            rs.celestialFactor = 1.0f;
            rs.tectonicProgress = 0.0f;
            rs.moistureBias = 0.20f;
            rs.tempBias = 0.04f;
        } else if (k < kOrderUnknownStart) {
            // Continental Breakup: Pangaea -> Modern World
            const float u = smoothstep01(0.0f, 1.0f, static_cast<float>((k - kOrderBreakupStart) / (kOrderUnknownStart - kOrderBreakupStart)));
            const int pct = static_cast<int>(std::lround(u * 100.0f));
            pt.phase = ChronoPhase::PangaeaBreakup;
            pt.precision = DatePrecision::UnknownSpan;
            pt.badgeText = "DRIFT " + std::to_string(pct) + "%";
            pt.eraSubtitle = "Pangaea -> Modern Continents  |  Date Unknown";
            rs.lightFactor = 1.0f;
            rs.skyClear = 1.0f;
            rs.landEmergence = 1.0f;
            rs.floraFactor = 1.0f;
            rs.celestialFactor = 1.0f;
            rs.tectonicProgress = u;
            rs.moistureBias = 0.20f * (1.0f - u) + 0.08f * u;
            rs.tempBias = 0.04f * (1.0f - u);
        } else {
            // Unknown Prehistoric Horizon bridging into early dated history (~3000 BCE)
            const float u = static_cast<float>((k - kOrderUnknownStart) / (kOrderCalendarStart - kOrderUnknownStart));
            pt.phase = ChronoPhase::UnknownPrehistory;
            pt.precision = DatePrecision::UnknownSpan;
            pt.badgeText = "~ ? ~";
            pt.eraSubtitle = "Pre-Calendar Horizon  |  Before c. 3000 BCE";
            rs.lightFactor = 1.0f;
            rs.skyClear = 1.0f;
            rs.landEmergence = 1.0f;
            rs.floraFactor = 1.0f;
            rs.celestialFactor = 1.0f;
            rs.tectonicProgress = 1.0f;
            rs.moistureBias = 0.08f * (1.0f - 0.25f * u);
            rs.tempBias = 0.0f;
        }
        return pt;
    }

    // Calendar Era (>= 3000 BCE)
    const HistoricalYear year = yearFromOrderKey(k).value_or(kCalendarFloorYear);
    pt.calendarYear = year;

    if (year < kAnchoredHistoryYear) {
        pt.phase = ChronoPhase::ApproximateHistory;
        pt.precision = DatePrecision::Approximate;
        // Uncertainty narrows as we approach the 853 BCE Assyrian/Israelite synchronism
        const float distToAnchor = static_cast<float>(kAnchoredHistoryYear - year);
        pt.uncertaintyYears = static_cast<uint16_t>(std::clamp(std::lround(distToAnchor * 0.08f), 10l, 200l));
    } else {
        pt.phase = ChronoPhase::AnchoredHistory;
        pt.precision = DatePrecision::Anchored;
        pt.uncertaintyYears = 0;
    }

    pt.badgeText = formatCalendarYear(year, pt.precision);
    pt.eraSubtitle = eraSubtitleForCalendarYear(year);

    // Populate paleo-climate & sea-level from ClimateEpochModel
    ClimateEpochModel model{};
    rs.lightFactor = 1.0f;
    rs.skyClear = 1.0f;
    rs.landEmergence = 1.0f;
    rs.floraFactor = 1.0f;
    rs.celestialFactor = 1.0f;
    rs.tectonicProgress = 1.0f;
    rs.seaLevelOffsetM = model.seaLevelOffsetMeters(year);
    rs.tempBias = model.temperatureDelta({35.0, 35.0}, year);
    if (year <= -3500) {
        const float t = std::clamp(static_cast<float>(-3500 - year) / 4000.0f, 0.0f, 1.0f);
        rs.moistureBias = 0.06f + 0.14f * t;
    } else if (year < -1200) {
        const float t = std::clamp(static_cast<float>(-1200 - year) / 2300.0f, 0.0f, 1.0f);
        rs.moistureBias = 0.06f * t;
    } else {
        rs.moistureBias = 0.0f;
    }

    return pt;
}

} // namespace increation::ChronoTimeline
