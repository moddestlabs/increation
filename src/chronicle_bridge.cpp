#include "increation/chronicle_bridge.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <sstream>

namespace increation {

namespace {

constexpr EraZoomRange kEraZooms[ChronicleBridge::kEraZoomCount] = {
    {"Full (3000 BCE - 100 CE)", "FULL",      -3000, 100,  -960},
    {"Patriarchs & Exodus",      "PATRIARCH", -2200, -1200, -1446},
    {"Kingdoms & Exile",         "KINGDOMS",  -1050, -400,  -586},
    {"1st Century CE",           "1ST CENT",  -10,   100,   30}
};

std::string toLowerCopy(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s) {
        out.push_back(static_cast<char>(std::tolower(c)));
    }
    return out;
}

int fuzzyScore(const std::string& queryLower, const std::string& haystack) {
    if (queryLower.empty()) return 10;
    const std::string h = toLowerCopy(haystack);
    if (h == queryLower) return 200;
    const size_t pos = h.find(queryLower);
    if (pos == 0) return 150;
    if (pos != std::string::npos) return 100 - static_cast<int>(std::min<size_t>(pos, 50));

    // Subsequence match
    size_t qi = 0;
    for (size_t hi = 0; hi < h.size() && qi < queryLower.size(); ++hi) {
        if (h[hi] == queryLower[qi]) ++qi;
    }
    return (qi == queryLower.size()) ? 40 : 0;
}

bool tryParseYearQuery(const std::string& raw, HistoricalYear& outYear) {
    std::string q = toLowerCopy(raw);
    while (!q.empty() && std::isspace(static_cast<unsigned char>(q.front()))) q.erase(q.begin());
    while (!q.empty() && std::isspace(static_cast<unsigned char>(q.back()))) q.pop_back();
    if (q.empty()) return false;

    bool isBce = false;
    bool isCe = false;
    if (q.find("bce") != std::string::npos || q.find("bc") != std::string::npos) isBce = true;
    else if (q.find("ce") != std::string::npos || q.find("ad") != std::string::npos) isCe = true;

    std::string digits;
    bool neg = false;
    for (char c : q) {
        if (c == '-' && digits.empty()) neg = true;
        else if (std::isdigit(static_cast<unsigned char>(c))) digits.push_back(c);
    }
    if (digits.empty()) return false;

    try {
        int val = std::stoi(digits);
        if (val > 4000) return false;
        if (isBce || neg) outYear = -std::abs(val);
        else if (isCe) outYear = std::abs(val);
        else outYear = val;
        outYear = std::clamp(outYear, HistoricalYear{-3000}, HistoricalYear{2000});
        return true;
    } catch (...) {
        return false;
    }
}

std::array<float, 3> unpackRgbaToRgb(uint32_t rgba) {
    return {
        static_cast<float>((rgba >> 24) & 0xFFu) / 255.0f,
        static_cast<float>((rgba >> 16) & 0xFFu) / 255.0f,
        static_cast<float>((rgba >> 8) & 0xFFu) / 255.0f
    };
}

} // namespace

bool ChronicleBridge::loadChronicle(const std::string& jsonPath, std::string* outError) {
    if (!chronicle_.loadFromJsonFile(jsonPath, outError)) {
        return false;
    }
    loaded_ = true;
    return setYear(currentYear_, true);
}

bool ChronicleBridge::setYear(HistoricalYear year, bool force) {
    const HistoricalYear clamped = std::clamp(year, HistoricalYear{-3000}, HistoricalYear{500});
    if (!force && loaded_ && clamped == currentYear_) {
        return false;
    }
    currentYear_ = clamped;
    if (!loaded_) return true;

    // Evaluate event-sourced chronicle (projection is only used for legacy Vec2f; we use LatLon directly)
    MapProjection dummyProj{};
    snapshot_ = chronicle_.evaluateAtYear(currentYear_, dummyProj);
    return true;
}

bool ChronicleBridge::stepYear(int32_t deltaYears) {
    return setYear(currentYear_ + deltaYears, false);
}

bool ChronicleBridge::findPoiLatLon(const std::string& poiId, LatLon& outLatLon) const {
    for (const auto& p : snapshot_.activePois) {
        if (p.id == poiId) {
            outLatLon = p.location;
            return true;
        }
    }
    for (const auto& p : chronicle_.pois()) {
        if (p.id == poiId) {
            outLatLon = p.location;
            return true;
        }
    }
    return false;
}

void ChronicleBridge::buildRenderData(std::vector<MapRoute>& outRoutes,
                                      std::vector<MapLabel>& outLabels,
                                      bool showEmpires,
                                      bool showRoutes,
                                      double revealBaseSec) const {
    outRoutes.clear();
    outLabels.clear();
    if (!loaded_) return;

    // 1. Active Empire Territory borders (cased dashed ribbons) & wide-tracked realm labels
    if (showEmpires) {
        for (const auto& emp : snapshot_.activeEmpires) {
            if (emp.boundaryPolygon.size() >= 3) {
                MapRoute border;
                border.id = "empire_" + emp.id;
                border.revealStartSec = revealBaseSec;
                border.revealEndSec = revealBaseSec + 0.1;
                border.widthKm = 4.5f;
                border.dashed = true;
                border.casing = true;
                border.pulseSpeed = 0.0f;

                const auto rgb = unpackRgbaToRgb(emp.bannerColorRGBA);
                border.color = {
                    std::min(1.0f, rgb[0] * 0.95f + 0.15f),
                    std::min(1.0f, rgb[1] * 0.95f + 0.15f),
                    std::min(1.0f, rgb[2] * 0.95f + 0.15f)
                };
                border.coreColor = {0.92f, 0.95f, 0.98f};

                for (const auto& pt : emp.boundaryPolygon) {
                    border.points.push_back({pt.latDeg, pt.lonDeg});
                }
                // Close polygon loop
                border.points.push_back({emp.boundaryPolygon.front().latDeg, emp.boundaryPolygon.front().lonDeg});
                outRoutes.push_back(std::move(border));
            }

            MapLabel banner;
            banner.text = emp.displayName;
            banner.lat = emp.bannerAnchor.latDeg;
            banner.lon = emp.bannerAnchor.lonDeg;
            banner.elevOffsetM = 250.0;
            banner.kind = "region";
            banner.minAltM = 220000.0;
            banner.maxAltM = 3500000.0;
            banner.appearSec = revealBaseSec;
            banner.pin = false;
            outLabels.push_back(std::move(banner));
        }
    }

    // 2. Active Trade Routes & Biblical Journeys (glowing amber/teal ribbons)
    if (showRoutes) {
        for (const auto& rt : snapshot_.activeRoutes) {
            MapRoute mr;
            mr.id = rt.id;
            mr.revealStartSec = revealBaseSec;
            mr.revealEndSec = revealBaseSec + 0.1;
            mr.widthKm = rt.isJourney ? 6.5f : 3.5f;
            mr.dashed = rt.isMaritime;
            mr.casing = true;
            mr.pulseSpeed = rt.isJourney ? 0.40f : 0.18f;

            if (rt.isJourney) {
                mr.color = {1.0f, 0.651f, 0.239f};     // Data amber #FFA63D
                mr.coreColor = {1.0f, 0.80f, 0.48f};
            } else if (rt.isMaritime) {
                mr.color = {0.184f, 0.639f, 0.690f};   // Comparison teal #2FA3B0
                mr.coreColor = {0.561f, 0.839f, 0.871f};
            } else {
                mr.color = {0.88f, 0.68f, 0.36f};
                mr.coreColor = {0.98f, 0.88f, 0.65f};
            }

            std::vector<std::string> chain;
            if (!rt.waypointPoiIds.empty()) {
                chain = rt.waypointPoiIds;
            } else {
                chain.push_back(rt.fromPoiId);
                chain.push_back(rt.toPoiId);
            }
            for (const auto& pid : chain) {
                LatLon ll{};
                if (findPoiLatLon(pid, ll)) {
                    mr.points.push_back({ll.latDeg, ll.lonDeg});
                }
            }
            if (mr.points.size() >= 2) {
                outRoutes.push_back(std::move(mr));
            }
        }
    }

    // 3. Active Historical POIs (altitude-tiered pins & labels)
    for (const auto& poi : snapshot_.activePois) {
        MapLabel lbl;
        lbl.text = poi.state.name;
        lbl.subtext = !poi.state.scriptureRef.empty() ? poi.state.scriptureRef : poi.state.subtitle;
        lbl.lat = poi.location.latDeg;
        lbl.lon = poi.location.lonDeg;
        lbl.elevOffsetM = 120.0;
        lbl.kind = "site";
        lbl.appearSec = revealBaseSec;
        lbl.pin = true;

        // Tiered altitude visibility so major capitals read from orbit and towns appear on zoom-in
        switch (poi.state.tier) {
            case SettlementTier::Metropolis:
                lbl.minAltM = 0.0;
                lbl.maxAltM = 3600000.0;
                break;
            case SettlementTier::Citadel:
                lbl.minAltM = 0.0;
                lbl.maxAltM = 2200000.0;
                break;
            case SettlementTier::Town:
                lbl.minAltM = 0.0;
                lbl.maxAltM = 1100000.0;
                break;
            default:
                lbl.minAltM = 0.0;
                lbl.maxAltM = 650000.0;
                break;
        }
        outLabels.push_back(std::move(lbl));
    }
}

bool ChronicleBridge::hitTestPoi(float mx, float my,
                                 uint32_t vpW, uint32_t vpH,
                                 const TerrainPass* terrain,
                                 const TileTerrainPass* tileTerrain,
                                 const CameraState& camera,
                                 ChronicleCardHud& outCard) const {
    if (!loaded_) return false;

    const bool useGlobe = (camera.globeBlend >= 0.5);
    const float hitRadiusPx = 28.0f * (static_cast<float>(vpH) / 1080.0f);
    float bestDist2 = hitRadiusPx * hitRadiusPx;
    const ResolvedPoi* bestPoi = nullptr;

    for (const auto& poi : snapshot_.activePois) {
        float sx = 0.0f, sy = 0.0f;
        bool projected = false;
        if (useGlobe) {
            projected = GlobePass::projectLatLonToScreen(poi.location.latDeg, poi.location.lonDeg,
                                                         camera, vpW, vpH, sx, sy);
        } else if (tileTerrain && tileTerrain->isReady()) {
            const float elevM = tileTerrain->sampleElevationM(poi.location.latDeg, poi.location.lonDeg) + 120.0f;
            projected = tileTerrain->projectLatLonToScreen(poi.location.latDeg, poi.location.lonDeg, elevM,
                                                           camera, vpW, vpH, sx, sy);
        } else if (terrain && terrain->isReady()) {
            const float elevM = terrain->sampleElevationM(poi.location.latDeg, poi.location.lonDeg) + 120.0f;
            projected = terrain->projectLatLonToScreen(poi.location.latDeg, poi.location.lonDeg, elevM,
                                                       camera, vpW, vpH, sx, sy);
        }
        if (!projected) continue;

        const float dx = mx - sx;
        const float dy = my - sy;
        const float d2 = dx * dx + dy * dy;
        if (d2 < bestDist2) {
            bestDist2 = d2;
            bestPoi = &poi;
        }
    }

    if (!bestPoi) return false;
    return buildCardForPoiId(bestPoi->id, outCard);
}

bool ChronicleBridge::buildCardForPoiId(const std::string& poiId, ChronicleCardHud& outCard) const {
    for (const auto& poi : snapshot_.activePois) {
        if (poi.id != poiId) continue;
        outCard.visible = true;
        outCard.title = poi.state.name;
        outCard.subtitle = poi.state.subtitle.empty() ? eraTitleForYear(currentYear_) : poi.state.subtitle;
        outCard.badge = !poi.state.scriptureRef.empty() ? poi.state.scriptureRef : formatYear(currentYear_);
        outCard.body = !poi.state.historicalNote.empty()
                           ? poi.state.historicalNote
                           : "Active historical locale in " + formatYear(currentYear_) + ".";
        outCard.footer = "Lat " + std::to_string(poi.location.latDeg).substr(0, 6) +
                         " N, Lon " + std::to_string(poi.location.lonDeg).substr(0, 6) + " E";
        return true;
    }
    return false;
}

bool ChronicleBridge::buildCardForEvent(const HistoricalEvent& ev, ChronicleCardHud& outCard) const {
    outCard.visible = true;
    outCard.title = ev.title;
    outCard.subtitle = formatYear(ev.year) + (ev.region.empty() ? "" : ("  |  " + ev.region));
    outCard.badge = !ev.scriptureRef.empty() ? ev.scriptureRef : (ev.isWorldwide ? "WORLDWIDE" : "EVENT");
    outCard.body = ev.summary;
    outCard.footer = ev.isWorldwide ? "Contemporaneous Global Event" : "Biblical & Ancient Near East Event";
    return true;
}

bool ChronicleBridge::buildCardForJourney(const TradeRouteEdge& route, ChronicleCardHud& outCard) const {
    outCard.visible = true;
    outCard.title = route.name;
    outCard.subtitle = formatYear(route.startYear) + " - " + formatYear(route.endYear);
    outCard.badge = !route.scriptureRef.empty() ? route.scriptureRef : (route.isJourney ? "JOURNEY" : "ROUTE");
    outCard.body = route.historicalNote;
    outCard.footer = route.isMaritime ? "Maritime & Coastal Route" : "Overland Historical Route";
    return true;
}

std::vector<SearchHit> ChronicleBridge::search(const std::string& query) const {
    std::vector<SearchHit> hits;
    const std::string qLower = toLowerCopy(query);

    // 1. Direct year jump (e.g., "586 bce", "70 ce", "-960")
    HistoricalYear parsedYear = 0;
    if (tryParseYearQuery(query, parsedYear)) {
        SearchHit h;
        h.kind = SearchHit::Kind::DirectYear;
        h.title = "Jump to " + formatYear(parsedYear);
        h.subtitle = eraTitleForYear(parsedYear);
        h.category = "YEAR";
        h.targetYear = parsedYear;
        h.hasYear = true;
        h.score = 260;
        hits.push_back(std::move(h));
    }

    // 2. Era zoom bookmarks
    for (int i = 0; i < kEraZoomCount; ++i) {
        const auto& ez = kEraZooms[i];
        const int sc = fuzzyScore(qLower, ez.label);
        if (sc > 0) {
            SearchHit h;
            h.kind = SearchHit::Kind::Era;
            h.id = std::to_string(i);
            h.title = ez.label;
            h.subtitle = "Focus timeline & jump to " + formatYear(ez.defaultJumpYear);
            h.category = "ERA";
            h.targetYear = ez.defaultJumpYear;
            h.hasYear = true;
            h.score = sc + 5;
            hits.push_back(std::move(h));
        }
    }

    if (loaded_) {
        // 3. Active & all POIs
        for (const auto& poi : chronicle_.pois()) {
            const auto kf = poi.evaluateAt(currentYear_);
            const std::string displayName = kf ? kf->name : (poi.keyframes.empty() ? poi.id : poi.keyframes.front().name);
            const std::string ref = kf ? kf->scriptureRef : "";
            const int sc = std::max(fuzzyScore(qLower, displayName), fuzzyScore(qLower, ref));
            if (sc > 0) {
                SearchHit h;
                h.kind = SearchHit::Kind::City;
                h.id = poi.id;
                h.title = displayName;
                h.subtitle = kf ? (kf->subtitle.empty() ? formatYear(currentYear_) : kf->subtitle)
                                : ("Founded " + formatYear(poi.keyframes.front().year));
                h.category = "CITY";
                h.lat = poi.location.latDeg;
                h.lon = poi.location.lonDeg;
                h.targetAltM = 220000.0;
                h.hasLocation = true;
                if (!kf && !poi.keyframes.empty()) {
                    h.targetYear = poi.keyframes.front().year;
                    h.hasYear = true;
                }
                h.score = sc + (kf ? 25 : 0);
                hits.push_back(std::move(h));
            }
        }

        // 4. Historical & Biblical Events
        for (const auto& ev : chronicle_.events()) {
            const int sc = std::max({fuzzyScore(qLower, ev.title),
                                     fuzzyScore(qLower, ev.scriptureRef),
                                     fuzzyScore(qLower, ev.region)});
            if (sc > 0) {
                SearchHit h;
                h.kind = SearchHit::Kind::Event;
                h.id = ev.id;
                h.title = ev.title;
                h.subtitle = formatYear(ev.year) + (ev.scriptureRef.empty() ? "" : ("  |  " + ev.scriptureRef));
                h.category = ev.isWorldwide ? "WORLD" : "EVENT";
                h.lat = ev.location.latDeg;
                h.lon = ev.location.lonDeg;
                h.targetAltM = 260000.0;
                h.targetYear = ev.year;
                h.hasYear = true;
                h.hasLocation = (ev.location.latDeg != 0.0 || ev.location.lonDeg != 0.0);
                h.score = sc + 15;
                hits.push_back(std::move(h));
            }
        }

        // 5. Biblical Journeys & Trade Routes
        for (const auto& rt : chronicle_.routes()) {
            const int sc = std::max(fuzzyScore(qLower, rt.name), fuzzyScore(qLower, rt.scriptureRef));
            if (sc > 0) {
                SearchHit h;
                h.kind = SearchHit::Kind::Journey;
                h.id = rt.id;
                h.title = rt.name;
                h.subtitle = formatYear(rt.startYear) + " - " + formatYear(rt.endYear);
                h.category = rt.isJourney ? "JOURNEY" : "ROUTE";
                LatLon ll{};
                if (findPoiLatLon(rt.fromPoiId, ll)) {
                    h.lat = ll.latDeg;
                    h.lon = ll.lonDeg;
                    h.targetAltM = 520000.0;
                    h.hasLocation = true;
                }
                h.targetYear = rt.startYear;
                h.hasYear = true;
                h.score = sc + (rt.isJourney ? 20 : 5);
                hits.push_back(std::move(h));
            }
        }
    }

    std::sort(hits.begin(), hits.end(), [](const SearchHit& a, const SearchHit& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.title < b.title;
    });
    if (hits.size() > 9) hits.resize(9);
    return hits;
}

const EraZoomRange& ChronicleBridge::eraZoomRange(int idx) {
    return kEraZooms[std::clamp(idx, 0, kEraZoomCount - 1)];
}

TimelineBarGeom ChronicleBridge::computeTimelineBarGeom(float vpW, float vpH) {
    const float uiScale = vpH / 1080.0f;
    TimelineBarGeom g;
    g.barW = std::min(vpW - 80.0f * uiScale, 860.0f * uiScale);
    g.barH = 74.0f * uiScale;
    g.barX = (vpW - g.barW) * 0.5f;
    g.barY = vpH - g.barH - 22.0f * uiScale;
    g.tabH = 22.0f * uiScale;
    g.tabY = g.barY + 8.0f * uiScale;
    g.trackX0 = g.barX + 26.0f * uiScale;
    g.trackX1 = g.barX + g.barW - 26.0f * uiScale;
    g.trackY = g.barY + g.barH - 22.0f * uiScale;
    return g;
}

bool ChronicleBridge::isPointInTimelineBar(float mx, float my, float vpW, float vpH) {
    const auto g = computeTimelineBarGeom(vpW, vpH);
    return mx >= g.barX && mx <= g.barX + g.barW && my >= g.barY && my <= g.barY + g.barH;
}

int ChronicleBridge::hitTestEraTab(float mx, float my, float vpW, float vpH) {
    const auto g = computeTimelineBarGeom(vpW, vpH);
    if (my < g.tabY || my > g.tabY + g.tabH) return -1;
    const float tabAreaW = g.trackX1 - g.trackX0;
    const float tabW = tabAreaW / static_cast<float>(kEraZoomCount);
    if (mx < g.trackX0 || mx > g.trackX1) return -1;
    const int idx = static_cast<int>((mx - g.trackX0) / tabW);
    return std::clamp(idx, 0, kEraZoomCount - 1);
}

HistoricalYear ChronicleBridge::yearFromTimelineX(float mx, float vpW, float vpH) const {
    const auto g = computeTimelineBarGeom(vpW, vpH);
    const float t = std::clamp((mx - g.trackX0) / std::max(1.0f, g.trackX1 - g.trackX0), 0.0f, 1.0f);
    const auto& r = eraZoomRange(eraZoomIdx_);
    return static_cast<HistoricalYear>(std::lround(static_cast<double>(r.minYear) +
                                                   static_cast<double>(r.maxYear - r.minYear) * t));
}

void ChronicleBridge::setEraZoomIndex(int idx, bool jumpIfOutOfRange) {
    eraZoomIdx_ = std::clamp(idx, 0, kEraZoomCount - 1);
    const auto& r = eraZoomRange(eraZoomIdx_);
    if (jumpIfOutOfRange && (currentYear_ < r.minYear || currentYear_ > r.maxYear)) {
        setYear(r.defaultJumpYear, false);
    }
}

std::string ChronicleBridge::formatYear(HistoricalYear year) {
    if (year < 0) return std::to_string(-year) + " BCE";
    if (year == 0) return "1 BCE";
    return std::to_string(year) + " CE";
}

std::string ChronicleBridge::eraTitleForYear(HistoricalYear year) {
    if (year < -2100) return "Early Ancient World";
    if (year < -1800) return "Patriarchal Era";
    if (year < -1400) return "Sojourn & Exodus";
    if (year < -1050) return "Judges & Conquest";
    if (year < -930)  return "United Monarchy";
    if (year < -586)  return "Divided Kingdom";
    if (year < -332)  return "Exile & Persian Return";
    if (year < -63)   return "Hellenistic Era";
    if (year <= 100)  return "1st Century CE";
    return "Late Antiquity";
}

} // namespace increation
