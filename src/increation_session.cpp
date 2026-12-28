#include "increation/increation_session.hpp"
#include "increation/landmark_mesh.hpp"
#include "eatscharted/cartographic_text.hpp"
#include "eatsbits/ui/glyph/vector_font.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <limits>
#include <map>
#include <queue>
#include <unordered_map>

namespace increation {

std::string IncreationSession::formatYear(HistoricalYear year) {
    if (year < 0) {
        return std::to_string(-year) + " BCE";
    }
    if (year == 0) {
        return "1 CE";
    }
    return std::to_string(year) + " CE";
}

void IncreationSession::bindToWorld(eatscharted::ChartWorld& world) {
    world.setEntitiesEnabled(false);
    world.setProceduralStandeesEnabled(false);
    world.setStrategicZoomEnabled(true);
    world.setUseDayNightCycle(false);
    world.setTimeOfDay(0.42f);
    world.setWeatherType(eatscharted::WeatherType::Clear, 0.0f);
    world.setExternalTerrainSampler([this](float wx, float wz) {
        return sampleChartField(wx, wz);
    });
    world.setCustomHudCallback([this, &world](eatsbits::ui::BatchRenderer2D& overlay, float vpW, float vpH) {
        renderTimelineHud(overlay, vpW, vpH, world.activeLod(), world.timeOfDay());
    });
    world.setCustomChunkOverlayCallback([this](std::vector<eatscharted::ChartVertex>& outVerts,
                                               float minX, float maxX, float minZ, float maxZ) {
        emitEmpireOverlaysToChunk(outVerts, minX, maxX, minZ, maxZ);
    });
}

void IncreationSession::configureRegion(const std::string& name,
                                        const GeoBounds& bounds,
                                        float worldWidth,
                                        float worldHeight,
                                        uint32_t seed) {
    regionName_ = name;
    routePathCache_.clear();
    MapProjection proj{};
    proj.bounds = bounds;
    proj.worldWidth = worldWidth;
    proj.worldHeight = worldHeight;
    atlas_.setProjection(proj);
    atlas_.setSeed(seed);
    if (!bounds.wrapLongitude) {
        atlas_.loadMediterraneanFallback();
    }
    rebuildRiverBanners();
}

bool IncreationSession::loadChronicle(const std::string& filePath, std::string* outError) {
    return chronicle_.loadFromJsonFile(filePath, outError);
}

bool IncreationSession::loadDem(const std::string& filePath, eatscharted::ChartWorld& world, std::string* outError) {
    if (!atlas_.loadDemFromFile(filePath, outError)) {
        return false;
    }
    routePathCache_.clear();
    world.invalidateChunks();
    return true;
}

bool IncreationSession::loadClimate(const std::string& filePath, eatscharted::ChartWorld& world, std::string* outError) {
    if (!atlas_.loadClimateFromFile(filePath, outError)) {
        return false;
    }
    world.invalidateChunks();
    return true;
}

bool IncreationSession::loadRivers(const std::string& filePath, eatscharted::ChartWorld& world, std::string* outError) {
    if (!atlas_.loadRiversFromFile(filePath, outError)) {
        return false;
    }
    rebuildRiverBanners();
    world.invalidateChunks();
    return true;
}

void IncreationSession::rebuildTradeSegments() {
    tradeSegments_.clear();
    tradeMinX_ = 1e30f; tradeMaxX_ = -1e30f;
    tradeMinZ_ = 1e30f; tradeMaxZ_ = -1e30f;

    std::unordered_map<std::string, Vec2f> poiPos;
    poiPos.reserve(activeSnapshot_.activePois.size());
    for (const auto& poi : activeSnapshot_.activePois) {
        poiPos[poi.id] = poi.worldPos;
    }

    auto routeAStar = [this](Vec2f start, Vec2f goal, bool isMaritime) -> std::vector<Vec2f> {
        constexpr float kCell = 8.0f;
        constexpr float kPad = 48.0f;
        const float minX = std::min(start.x, goal.x) - kPad;
        const float maxX = std::max(start.x, goal.x) + kPad;
        const float minZ = std::min(start.y, goal.y) - kPad;
        const float maxZ = std::max(start.y, goal.y) + kPad;

        const int gw = std::clamp(static_cast<int>(std::ceil((maxX - minX) / kCell)) + 1, 4, 140);
        const int gh = std::clamp(static_cast<int>(std::ceil((maxZ - minZ) / kCell)) + 1, 4, 140);
        const float stepX = (maxX - minX) / static_cast<float>(gw - 1);
        const float stepZ = (maxZ - minZ) / static_cast<float>(gh - 1);

        auto toIdx = [gw](int ix, int iz) noexcept -> int { return iz * gw + ix; };
        auto toWorld = [minX, minZ, stepX, stepZ](int ix, int iz) noexcept -> Vec2f {
            return {minX + static_cast<float>(ix) * stepX, minZ + static_cast<float>(iz) * stepZ};
        };

        const int sx = std::clamp(static_cast<int>(std::round((start.x - minX) / stepX)), 0, gw - 1);
        const int sz = std::clamp(static_cast<int>(std::round((start.y - minZ) / stepZ)), 0, gh - 1);
        const int gx = std::clamp(static_cast<int>(std::round((goal.x - minX) / stepX)), 0, gw - 1);
        const int gz = std::clamp(static_cast<int>(std::round((goal.y - minZ) / stepZ)), 0, gh - 1);

        const int total = gw * gh;
        std::vector<float> cellCost(static_cast<size_t>(total), 1.0f);
        for (int iz = 0; iz < gh; ++iz) {
            for (int ix = 0; ix < gw; ++ix) {
                const Vec2f wp = toWorld(ix, iz);
                const auto sample = atlas_.sampleAt(wp, currentYear_, &activeSnapshot_.activeMutations);
                const bool isWater = (sample.sdfCoast <= 0.0f);
                const float dStart = std::hypot(wp.x - start.x, wp.y - start.y);
                const float dGoal = std::hypot(wp.x - goal.x, wp.y - goal.y);
                const bool nearPort = (dStart < 14.0f || dGoal < 14.0f);

                float cost = 1.0f;
                if (isMaritime) {
                    if (!isWater && !nearPort) {
                        cost = 45.0f;
                    } else if (isWater && sample.sdfCoast > -2.5f) {
                        cost = 0.85f; // Coastal shipping lanes hug shorelines slightly
                    } else {
                        cost = 1.15f;
                    }
                } else {
                    if (isWater) {
                        cost = nearPort ? 3.5f : 38.0f;
                    } else {
                        cost = 1.0f + std::max(0.0f, sample.elevation) * 0.65f;
                    }
                }
                cellCost[static_cast<size_t>(toIdx(ix, iz))] = cost;
            }
        }

        const int startIdx = toIdx(sx, sz);
        const int goalIdx = toIdx(gx, gz);
        std::vector<float> gScore(static_cast<size_t>(total), std::numeric_limits<float>::infinity());
        std::vector<int> cameFrom(static_cast<size_t>(total), -1);

        using Node = std::pair<float, int>;
        std::priority_queue<Node, std::vector<Node>, std::greater<Node>> open;
        gScore[static_cast<size_t>(startIdx)] = 0.0f;
        open.push({0.0f, startIdx});

        constexpr int kDx[8] = {1, -1, 0, 0, 1, 1, -1, -1};
        constexpr int kDz[8] = {0, 0, 1, -1, 1, -1, 1, -1};
        constexpr float kDist[8] = {1.0f, 1.0f, 1.0f, 1.0f, 1.4142f, 1.4142f, 1.4142f, 1.4142f};

        int expansions = 0;
        while (!open.empty() && expansions < 16000) {
            const auto [fCur, cur] = open.top();
            open.pop();
            ++expansions;
            if (cur == goalIdx) break;
            if (fCur > gScore[static_cast<size_t>(cur)] + 5000.0f) continue;

            const int cx = cur % gw;
            const int cz = cur / gw;
            for (int d = 0; d < 8; ++d) {
                const int nx = cx + kDx[d];
                const int nz = cz + kDz[d];
                if (nx < 0 || nx >= gw || nz < 0 || nz >= gh) continue;
                const int nIdx = toIdx(nx, nz);
                const float stepCost = kDist[d] * cellCost[static_cast<size_t>(nIdx)];
                const float tentative = gScore[static_cast<size_t>(cur)] + stepCost;
                if (tentative < gScore[static_cast<size_t>(nIdx)]) {
                    gScore[static_cast<size_t>(nIdx)] = tentative;
                    cameFrom[static_cast<size_t>(nIdx)] = cur;
                    const float h = std::hypot(static_cast<float>(gx - nx), static_cast<float>(gz - nz));
                    open.push({tentative + h, nIdx});
                }
            }
        }

        std::vector<Vec2f> pts;
        if (cameFrom[static_cast<size_t>(goalIdx)] == -1 && goalIdx != startIdx) {
            return {start, goal};
        }
        int cur = goalIdx;
        while (cur != -1) {
            pts.push_back(toWorld(cur % gw, cur / gw));
            if (cur == startIdx) break;
            cur = cameFrom[static_cast<size_t>(cur)];
        }
        std::reverse(pts.begin(), pts.end());
        if (!pts.empty()) {
            pts.front() = start;
            pts.back() = goal;
        }

        // Single Laplacian smoothing pass so grid stair-stepping becomes organic cartographic curves
        if (pts.size() >= 3) {
            std::vector<Vec2f> smoothed = pts;
            for (size_t i = 1; i + 1 < pts.size(); ++i) {
                smoothed[i] = {
                    (pts[i - 1].x + pts[i].x * 2.0f + pts[i + 1].x) * 0.25f,
                    (pts[i - 1].y + pts[i].y * 2.0f + pts[i + 1].y) * 0.25f
                };
            }
            pts = std::move(smoothed);
        }
        return pts;
    };

    for (const auto& route : activeSnapshot_.activeRoutes) {
        std::vector<Vec2f> stops;
        if (route.waypointPoiIds.size() >= 2) {
            for (const auto& wpId : route.waypointPoiIds) {
                if (auto it = poiPos.find(wpId); it != poiPos.end()) {
                    stops.push_back(it->second);
                } else if (const auto* rawPoi = chronicle_.findPoiById(wpId)) {
                    stops.push_back(atlas_.projection().latLonToWorld(rawPoi->location));
                }
            }
        } else {
            auto itA = poiPos.find(route.fromPoiId);
            auto itB = poiPos.find(route.toPoiId);
            if (itA != poiPos.end() && itB != poiPos.end()) {
                stops.push_back(itA->second);
                stops.push_back(itB->second);
            }
        }
        if (stops.size() < 2) continue;

        auto cacheIt = routePathCache_.find(route.id);
        if (cacheIt == routePathCache_.end()) {
            const auto& proj = atlas_.projection();
            std::vector<Vec2f> combined;
            for (size_t s = 0; s + 1 < stops.size(); ++s) {
                const Vec2f pStart = stops[s];
                const Vec2f pGoalWrapped{pStart.x + proj.wrappedDeltaX(pStart.x, stops[s + 1].x), stops[s + 1].y};
                auto leg = routeAStar(pStart, pGoalWrapped, route.isMaritime);
                if (!combined.empty() && !leg.empty()) {
                    leg.erase(leg.begin());
                }
                combined.insert(combined.end(), leg.begin(), leg.end());
            }
            cacheIt = routePathCache_.emplace(route.id, std::move(combined)).first;
        }
        const auto& pts = cacheIt->second;
        const auto& proj = atlas_.projection();
        const bool wrapLon = proj.bounds.wrapLongitude && proj.worldWidth > 0.0f;
        const float halfW = proj.worldWidth * 0.5f;
        float arc = 0.0f;
        for (size_t i = 0; i + 1 < pts.size(); ++i) {
            const float rawSegLen = std::hypot(pts[i + 1].x - pts[i].x, pts[i + 1].y - pts[i].y);
            if (rawSegLen < 0.1f) continue;
            Vec2f a = wrapLon ? Vec2f{proj.wrapWorldX(pts[i].x), pts[i].y} : pts[i];
            Vec2f b = wrapLon ? Vec2f{proj.wrapWorldX(pts[i + 1].x), pts[i + 1].y} : pts[i + 1];
            if (wrapLon && std::abs(b.x - a.x) > halfW) {
                // Skip seam-spanning segment chord across +/-180 deg
                arc += rawSegLen;
                continue;
            }
            tradeSegments_.push_back(RoutedTradeSegment{a, b, arc, route.isMaritime, route.isRoyalHighway});
            tradeMinX_ = std::min({tradeMinX_, a.x, b.x});
            tradeMaxX_ = std::max({tradeMaxX_, a.x, b.x});
            tradeMinZ_ = std::min({tradeMinZ_, a.y, b.y});
            tradeMaxZ_ = std::max({tradeMaxZ_, a.y, b.y});
            arc += rawSegLen;
        }
    }
}

namespace {

bool snapshotsVisuallyEqual(const WorldEpochSnapshot& a, const WorldEpochSnapshot& b) noexcept {
    if (a.activePois.size() != b.activePois.size() ||
        a.activeRoutes.size() != b.activeRoutes.size() ||
        a.activeEmpires.size() != b.activeEmpires.size() ||
        a.activeMutations.size() != b.activeMutations.size()) {
        return false;
    }
    for (size_t i = 0; i < a.activePois.size(); ++i) {
        if (a.activePois[i].id != b.activePois[i].id ||
            a.activePois[i].state.name != b.activePois[i].state.name ||
            a.activePois[i].state.tier != b.activePois[i].state.tier ||
            a.activePois[i].state.wonder != b.activePois[i].state.wonder) {
            return false;
        }
    }
    for (size_t i = 0; i < a.activeRoutes.size(); ++i) {
        if (a.activeRoutes[i].id != b.activeRoutes[i].id) return false;
    }
    for (size_t i = 0; i < a.activeEmpires.size(); ++i) {
        if (a.activeEmpires[i].id != b.activeEmpires[i].id) return false;
    }
    for (size_t i = 0; i < a.activeMutations.size(); ++i) {
        if (a.activeMutations[i].id != b.activeMutations[i].id) return false;
    }
    return true;
}

} // namespace

bool IncreationSession::setYear(HistoricalYear year, eatscharted::ChartWorld& world, bool announceBanner, bool forceRebuild) {
    const HistoricalYear prevYear = currentYear_;
    currentYear_ = year;

    WorldEpochSnapshot nextSnap = chronicle_.evaluateAtYear(year, atlas_.projection());
    const bool seaChanged = std::abs(atlas_.epochModel().seaLevelOffsetMeters(year) -
                                     atlas_.epochModel().seaLevelOffsetMeters(prevYear)) > 0.25f;
    const bool stateChanged = forceRebuild || !hasEvaluatedYear_ || seaChanged || !snapshotsVisuallyEqual(activeSnapshot_, nextSnap);

    const std::string yearStr = formatYear(currentYear_);
    world.hero().activeRegionSub = yearStr;

    if (!stateChanged) {
        activeSnapshot_.year = year;
        activeSnapshot_.activeEvents = std::move(nextSnap.activeEvents);
        if (announceBanner) {
            world.triggerLocaleDiscovery(yearStr, world.hero().activeRegionName);
        }
        return false;
    }

    hasEvaluatedYear_ = true;
    activeSnapshot_ = std::move(nextSnap);
    rebuildTradeSegments();
    rebuildEmpireOverlays();
    rebuildWorldCustomOverlays(world);

    // Update hero HUD region title
    if (!activeSnapshot_.activeEmpires.empty()) {
        world.hero().activeRegionName = activeSnapshot_.activeEmpires.back().displayName;
    } else {
        world.hero().activeRegionName = regionName_;
    }

    world.invalidateChunks();

    if (announceBanner) {
        world.triggerLocaleDiscovery(yearStr, world.hero().activeRegionName);
    }
    return true;
}

void IncreationSession::rebuildWorldCustomOverlays(eatscharted::ChartWorld& world) {
    world.clearCustomOverlays();

    // 1. Place active historical POIs as 2.5D standees + priority-ordered, collision-aware calligraphic labels
    const auto& proj = atlas_.projection();
    const bool wrapLon = proj.bounds.wrapLongitude && proj.worldWidth > 0.0f;
    const float halfW = proj.worldWidth * 0.5f;
    constexpr float kSeamMirrorMargin = 160.0f;

    struct LabelRect {
        float minX, maxX, minZ, maxZ;
    };
    auto rectsOverlapArea = [](const LabelRect& a, const LabelRect& b) noexcept -> float {
        const float ox = std::min(a.maxX, b.maxX) - std::max(a.minX, b.minX);
        const float oz = std::min(a.maxZ, b.maxZ) - std::max(a.minZ, b.minZ);
        return (ox > 0.0f && oz > 0.0f) ? (ox * oz) : 0.0f;
    };

    // Collect 3D landmark footprints so placed labels avoid covering neighboring cities/wonders
    std::vector<LabelRect> standeeFootprints;
    standeeFootprints.reserve(activeSnapshot_.activePois.size());
    for (const auto& poi : activeSnapshot_.activePois) {
        const auto [w, h] = landmarkBaseFootprint(poi.state);
        const float rx = std::max(2.0f, w * 0.50f);
        const float rz = std::max(2.0f, h * 0.45f);
        standeeFootprints.push_back(LabelRect{
            poi.worldPos.x - rx, poi.worldPos.x + rx,
            poi.worldPos.y - rz, poi.worldPos.y + rz
        });
    }

    // Place warm city point lights (low-poly 3D landmark meshes are emitted per-chunk in emitEmpireOverlaysToChunk)
    auto emitPoiLightAtX = [&](const ResolvedPoi& poi, float px, float y) {
        if (poi.state.tier != SettlementTier::Ruins) {
            world.addPointLight(
                eatscharted::Vec3f{px, y + 2.5f, poi.worldPos.y - 1.0f},
                16.0f,
                eatscharted::Vec3f{1.0f, 0.80f, 0.45f},
                poi.state.tier == SettlementTier::Metropolis ? 1.45f : 1.15f
            );
        }
    };

    for (const auto& poi : activeSnapshot_.activePois) {
        const auto sample = sampleChartField(poi.worldPos.x, poi.worldPos.y);
        const float y = std::max(0.08f, sample.elevation);

        emitPoiLightAtX(poi, poi.worldPos.x, y);
        if (wrapLon) {
            if (poi.worldPos.x < -halfW + kSeamMirrorMargin) {
                emitPoiLightAtX(poi, poi.worldPos.x + proj.worldWidth, y);
            } else if (poi.worldPos.x > halfW - kSeamMirrorMargin) {
                emitPoiLightAtX(poi, poi.worldPos.x - proj.worldWidth, y);
            }
        }
    }

    // Sort POIs by cartographic priority so major capitals & wonders claim prime label space first
    auto poiPriority = [](const PoiKeyframe& kf) noexcept -> int {
        int p = (kf.wonder != WonderId::None && kf.tier != SettlementTier::Ruins) ? 100 : 0;
        switch (kf.tier) {
            case SettlementTier::Metropolis: return p + 50;
            case SettlementTier::Citadel:    return p + 35;
            case SettlementTier::Town:       return p + 20;
            case SettlementTier::Ruins:      return p + 15;
            case SettlementTier::Hamlet:     return p + 10;
            case SettlementTier::Camp:       return p + 5;
            default:                         return p + 10;
        }
    };

    std::vector<size_t> order(activeSnapshot_.activePois.size());
    for (size_t i = 0; i < order.size(); ++i) order[i] = i;
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        return poiPriority(activeSnapshot_.activePois[a].state) >
               poiPriority(activeSnapshot_.activePois[b].state);
    });

    std::vector<LabelRect> placedLod0;
    std::vector<LabelRect> placedLod1;
    placedLod0.reserve(order.size());
    placedLod1.reserve(order.size());

    for (const size_t idx : order) {
        const auto& poi = activeSnapshot_.activePois[idx];
        if (poi.state.name.empty()) continue;

        const bool isMajor = (poi.state.tier == SettlementTier::Metropolis) ||
                             (poi.state.wonder != WonderId::None && poi.state.tier != SettlementTier::Ruins);
        const bool isMidTier = isMajor || (poi.state.tier == SettlementTier::Citadel);

        float letterSize = 1.55f;
        if (isMajor) {
            letterSize = 2.15f;
        } else if (poi.state.tier == SettlementTier::Citadel) {
            letterSize = 1.80f;
        } else if (poi.state.tier == SettlementTier::Hamlet || poi.state.tier == SettlementTier::Camp) {
            letterSize = 1.35f;
        }

        const float halfSpan = std::max(5.2f, static_cast<float>(poi.state.name.size()) * letterSize * 0.44f);
        const float halfH = letterSize * 0.85f;
        const auto [sw, sh] = landmarkBaseFootprint(poi.state);
        const float clearZ = sh * 0.55f + halfH + 1.1f;
        const float clearX = sw * 0.50f + halfSpan + 1.2f;

        // 8 radial candidate offsets (South, North, East, West, SE, SW, NE, NW)
        struct OffsetCand { float dx, dz, arch; };
        const OffsetCand cands[8] = {
            { 0.0f,         +clearZ,         +1.0f}, // S (classic default)
            { 0.0f,         -clearZ,         -0.8f}, // N
            {+clearX,        0.0f,           +0.6f}, // E
            {-clearX,        0.0f,           +0.6f}, // W
            {+clearX * 0.72f, +clearZ * 0.85f, +0.8f}, // SE
            {-clearX * 0.72f, +clearZ * 0.85f, +0.8f}, // SW
            {+clearX * 0.72f, -clearZ * 0.85f, -0.7f}, // NE
            {-clearX * 0.72f, -clearZ * 0.85f, -0.7f}, // NW
        };

        int bestCand = -1;
        float bestPenalty = std::numeric_limits<float>::infinity();
        LabelRect bestRect{};

        for (int ci = 0; ci < 8; ++ci) {
            const float cx = poi.worldPos.x + cands[ci].dx;
            const float cz = poi.worldPos.y + cands[ci].dz;
            const LabelRect candRect{cx - halfSpan - 0.8f, cx + halfSpan + 0.8f,
                                     cz - halfH - 0.6f,    cz + halfH + 0.6f};

            float penalty = 0.0f;
            for (const auto& pr : placedLod0) {
                penalty += rectsOverlapArea(candRect, pr) * 4.0f;
            }
            for (size_t si = 0; si < standeeFootprints.size(); ++si) {
                if (si == idx) continue;
                penalty += rectsOverlapArea(candRect, standeeFootprints[si]) * 2.5f;
            }

            if (penalty < bestPenalty) {
                bestPenalty = penalty;
                bestCand = ci;
                bestRect = candRect;
                if (penalty <= 0.001f) break; // Found a completely clean slot!
            }
        }

        // Suppress secondary labels that cannot fit without overlapping (hover tooltip still reveals them)
        if (bestCand < 0 || (!isMajor && bestPenalty > 0.5f)) {
            continue;
        }

        placedLod0.push_back(bestRect);

        // Determine upper LOD visibility: major/citadel sites stay up to LOD 1 if clean there; minor sites LOD 0 only
        int maxLod = 0;
        if (isMidTier) {
            bool lod1Clean = true;
            const LabelRect lod1Rect{
                bestRect.minX - 2.5f, bestRect.maxX + 2.5f,
                bestRect.minZ - 2.0f, bestRect.maxZ + 2.0f
            };
            for (const auto& pr : placedLod1) {
                if (rectsOverlapArea(lod1Rect, pr) > 0.01f) {
                    lod1Clean = false;
                    break;
                }
            }
            if (isMajor || lod1Clean) {
                maxLod = 1;
                placedLod1.push_back(lod1Rect);
            }
        }

        const float cx = poi.worldPos.x + cands[bestCand].dx;
        const float cz = poi.worldPos.y + cands[bestCand].dz;
        const float arch = cands[bestCand].arch;

        auto emitPoiBannerAtX = [&](float bx) {
            world.addCustomBanner(
                poi.state.name,
                eatscharted::Vec2f{bx - halfSpan, cz},
                eatscharted::Vec2f{bx,            cz + arch},
                eatscharted::Vec2f{bx + halfSpan, cz},
                letterSize,
                /*minLod=*/0,
                /*maxLod=*/maxLod
            );
        };
        emitPoiBannerAtX(cx);
        if (wrapLon) {
            if (cx < -halfW + kSeamMirrorMargin) {
                emitPoiBannerAtX(cx + proj.worldWidth);
            } else if (cx > halfW - kSeamMirrorMargin) {
                emitPoiBannerAtX(cx - proj.worldWidth);
            }
        }
    }

    // 2. Place active empire calligraphic realm banners
    // Hidden by default at close zoom (LOD 0) so populated regions stay uncluttered; visible at macro zoom (LOD 1+)
    const int empireMinLod = showRegionalLabelsClose_ ? 0 : 1;
    for (const auto& emp : activeSnapshot_.activeEmpires) {
        if (emp.displayName.empty()) continue;
        const Vec2f anchor = proj.latLonToWorld(emp.bannerAnchor);
        const float halfSpan = std::max(18.0f, static_cast<float>(emp.displayName.size()) * 2.1f);
        auto emitEmpireBanner = [&](float ax) {
            world.addCustomBanner(
                emp.displayName,
                eatscharted::Vec2f{ax - halfSpan, anchor.y + 2.0f},
                eatscharted::Vec2f{ax,            anchor.y - 3.5f},
                eatscharted::Vec2f{ax + halfSpan, anchor.y + 2.0f},
                3.6f,
                /*minLod=*/empireMinLod,
                /*maxLod=*/99
            );
        };
        emitEmpireBanner(anchor.x);
        if (wrapLon) {
            if (anchor.x < -halfW + kSeamMirrorMargin) {
                emitEmpireBanner(anchor.x + proj.worldWidth);
            } else if (anchor.x > halfW - kSeamMirrorMargin) {
                emitEmpireBanner(anchor.x - proj.worldWidth);
            }
        }
    }
}

bool IncreationSession::setShowRegionalLabelsClose(bool enabled, eatscharted::ChartWorld& world) {
    if (showRegionalLabelsClose_ == enabled) return false;
    showRegionalLabelsClose_ = enabled;
    rebuildWorldCustomOverlays(world);
    world.invalidateChunks();
    world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
    return true;
}

bool IncreationSession::toggleRegionalLabelsClose(eatscharted::ChartWorld& world) {
    return setShowRegionalLabelsClose(!showRegionalLabelsClose_, world);
}

bool IncreationSession::setShowBorders(bool enabled, eatscharted::ChartWorld& world) {
    if (showBorders_ == enabled) return false;
    showBorders_ = enabled;
    world.invalidateChunks();
    world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
    return true;
}

bool IncreationSession::toggleBorders(eatscharted::ChartWorld& world) {
    return setShowBorders(!showBorders_, world);
}

bool IncreationSession::stepYear(int32_t deltaYears, eatscharted::ChartWorld& world) {
    HistoricalYear next = std::clamp(currentYear_ + deltaYears, -3000, 600);
    if (next == 0) {
        next = (deltaYears > 0) ? 1 : -1;
    }
    const bool rebuilt = setYear(next, world, true, false);
    if (rebuilt) {
        world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
    }
    std::cout << "[Increation] Time Scrub -> " << formatYear(currentYear_)
              << " (" << activeSnapshot_.activePois.size() << " active POIs, "
              << activeSnapshot_.activeRoutes.size() << " routes, "
              << activeSnapshot_.activeMutations.size() << " mutations"
              << (rebuilt ? ", world updated" : ", HUD only") << ")\n";
    return rebuilt;
}

void IncreationSession::setHeroLatLon(LatLon geo, eatscharted::ChartWorld& world) {
    const Vec2f pos = atlas_.projection().latLonToWorld(geo);
    const auto sample = sampleChartField(pos.x, pos.y);
    const float y = std::max(0.15f, sample.elevation);
    world.hero().pos = eatscharted::Vec3f{pos.x, y, pos.y};
    auto& cam = world.camera();
    const float camHeight = world.isStrategicZoomEnabled()
        ? (28.0f * std::pow(2400.0f / 28.0f, cam.atlasZoom))
        : std::lerp(28.0f, 82.0f, cam.atlasZoom);
    const float camBackZ = world.isStrategicZoomEnabled()
        ? (camHeight * std::lerp(0.89f, 0.12f, std::pow(cam.atlasZoom, 0.72f)))
        : std::lerp(25.0f, 22.0f, cam.atlasZoom);
    cam.target = world.hero().pos;
    cam.position = eatscharted::Vec3f{pos.x, y + camHeight, pos.y - camBackZ};
}

bool IncreationSession::enforceWorldBoundsAndWrap(eatscharted::ChartWorld& world) {
    const auto& proj = atlas_.projection();
    bool wrapped = false;

    // 1. East-West seamless longitude wrap across +/-180 deg
    if (proj.bounds.wrapLongitude && proj.worldWidth > 0.0f) {
        const float halfW = proj.worldWidth * 0.5f;
        const float hx = world.hero().pos.x;
        if (hx < -halfW || hx >= halfW) {
            const float newX = proj.wrapWorldX(hx);
            const float shift = newX - hx;
            world.hero().pos.x = newX;
            world.camera().position.x += shift;
            world.camera().target.x += shift;
            world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
            wrapped = true;
        }
    }

    // 2. Polar cap boundary (|lat| <= 78 deg in global mode, or slice lat bounds)
    const double maxLat = proj.bounds.wrapLongitude ? 78.0 : proj.bounds.maxLatDeg;
    const double minLat = proj.bounds.wrapLongitude ? -78.0 : proj.bounds.minLatDeg;
    const float zA = proj.latLonToWorld(LatLon{minLat, 0.0}).y;
    const float zB = proj.latLonToWorld(LatLon{maxLat, 0.0}).y;
    const float minZ = std::min(zA, zB);
    const float maxZ = std::max(zA, zB);
    if (world.hero().pos.z < minZ) {
        world.hero().pos.z = minZ;
    } else if (world.hero().pos.z > maxZ) {
        world.hero().pos.z = maxZ;
    }

    return wrapped;
}

bool IncreationSession::fastTravelToPoiIndex(size_t index, eatscharted::ChartWorld& world) {
    if (index >= activeSnapshot_.activePois.size()) {
        return false;
    }
    const auto& poi = activeSnapshot_.activePois[index];
    const auto sample = sampleChartField(poi.worldPos.x, poi.worldPos.y);
    const float y = std::max(0.15f, sample.elevation);
    world.hero().pos = eatscharted::Vec3f{poi.worldPos.x, y, poi.worldPos.y};

    // Snap camera immediately to the destination city so fast-travel feels instantaneous
    auto& cam = world.camera();
    const float camHeight = world.isStrategicZoomEnabled()
        ? (28.0f * std::pow(2400.0f / 28.0f, cam.atlasZoom))
        : std::lerp(28.0f, 82.0f, cam.atlasZoom);
    const float camBackZ = world.isStrategicZoomEnabled()
        ? (camHeight * std::lerp(0.89f, 0.12f, std::pow(cam.atlasZoom, 0.72f)))
        : std::lerp(25.0f, 22.0f, cam.atlasZoom);
    cam.target = world.hero().pos;
    cam.position = eatscharted::Vec3f{poi.worldPos.x, y + camHeight, poi.worldPos.y - camBackZ};

    world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
    world.triggerLocaleDiscovery(poi.state.name, poi.state.subtitle + " (" + formatYear(currentYear_) + ")");
    std::cout << "[Increation] Fast-Travel -> " << poi.state.name << " (" << formatYear(currentYear_) << ")\n";
    return true;
}

bool IncreationSession::fastTravelToPoiId(const std::string& poiId, eatscharted::ChartWorld& world) {
    for (size_t i = 0; i < activeSnapshot_.activePois.size(); ++i) {
        if (activeSnapshot_.activePois[i].id == poiId) {
            const bool ok = fastTravelToPoiIndex(i, world);
            if (ok) inspectPoiId(poiId);
            return ok;
        }
    }
    return false;
}

bool IncreationSession::jumpToEvent(const HistoricalEvent& ev, eatscharted::ChartWorld& world) {
    setYear(ev.year, world, false);
    if (!ev.poiId.empty() && fastTravelToPoiId(ev.poiId, world)) {
        // Teleported directly to the event's active POI
    } else if (ev.location.latDeg != 0.0 || ev.location.lonDeg != 0.0) {
        setHeroLatLon(ev.location, world);
        world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
    } else {
        world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
    }
    inspectEvent(ev);
    world.triggerLocaleDiscovery(ev.title, formatYear(ev.year) + (ev.scriptureRef.empty() ? "" : " | " + ev.scriptureRef));
    return true;
}

bool IncreationSession::jumpToJourney(const TradeRouteEdge& route, eatscharted::ChartWorld& world) {
    const HistoricalYear jumpYear = (currentYear_ >= route.startYear && currentYear_ <= route.endYear)
                                        ? currentYear_
                                        : route.startYear;
    setYear(jumpYear, world, false);
    if (!route.fromPoiId.empty()) {
        fastTravelToPoiId(route.fromPoiId, world);
    } else {
        world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
    }
    inspectJourney(route);
    world.triggerLocaleDiscovery(route.name, formatYear(jumpYear) + (route.scriptureRef.empty() ? "" : " | " + route.scriptureRef));
    return true;
}

std::vector<ResolvedPoi> IncreationSession::searchActivePois(const std::string& query) const {
    auto toLower = [](std::string s) {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const std::string q = toLower(query);
    std::vector<ResolvedPoi> results;
    for (const auto& poi : activeSnapshot_.activePois) {
        if (q.empty() ||
            toLower(poi.state.name).find(q) != std::string::npos ||
            toLower(poi.state.subtitle).find(q) != std::string::npos ||
            toLower(poi.id).find(q) != std::string::npos) {
            results.push_back(poi);
        }
    }
    return results;
}

void IncreationSession::rebuildEmpireOverlays() {
    empireOverlays_.clear();
    const auto& proj = atlas_.projection();
    const bool wrapLon = proj.bounds.wrapLongitude && proj.worldWidth > 0.0f;

    for (const auto& emp : activeSnapshot_.activeEmpires) {
        if (emp.boundaryPolygon.size() < 3) continue;
        CachedEmpireOverlay ov{};
        const uint32_t r = (emp.bannerColorRGBA >> 24u) & 0xFFu;
        const uint32_t g = (emp.bannerColorRGBA >> 16u) & 0xFFu;
        const uint32_t b = (emp.bannerColorRGBA >> 8u) & 0xFFu;
        ov.packedRgb = r | (g << 8u) | (b << 16u);
        ov.poly.reserve(emp.boundaryPolygon.size());

        double signedArea2 = 0.0;
        for (const auto& ll : emp.boundaryPolygon) {
            Vec2f p = proj.latLonToWorld(ll);
            if (wrapLon && !ov.poly.empty()) {
                // Keep consecutive polygon vertices contiguous even if an empire crosses +/-180 deg
                p.x = ov.poly.back().x + proj.wrappedDeltaX(ov.poly.back().x, p.x);
            }
            ov.minX = std::min(ov.minX, p.x);
            ov.maxX = std::max(ov.maxX, p.x);
            ov.minZ = std::min(ov.minZ, p.y);
            ov.maxZ = std::max(ov.maxZ, p.y);
            ov.poly.push_back(p);
        }
        for (size_t i = 0; i < ov.poly.size(); ++i) {
            const Vec2f a = ov.poly[i];
            const Vec2f bPt = ov.poly[(i + 1) % ov.poly.size()];
            signedArea2 += static_cast<double>(a.x) * bPt.y - static_cast<double>(bPt.x) * a.y;
        }
        ov.ccwWinding = (signedArea2 > 0.0);
        empireOverlays_.push_back(std::move(ov));
    }
}

void IncreationSession::emitEmpireOverlaysToChunk(std::vector<eatscharted::ChartVertex>& outVerts,
                                                  float minX, float maxX, float minZ, float maxZ) const {
    const float chunkSpan   = std::max(32.0f, maxX - minX);
    const float lodFactor   = std::max(1.0f, chunkSpan / 32.0f);

    if (showBorders_ && !empireOverlays_.empty()) {
        const auto& proj = atlas_.projection();
        const bool wrapLon = proj.bounds.wrapLongitude && proj.worldWidth > 0.0f;
        const float shifts[3] = {0.0f, -proj.worldWidth, proj.worldWidth};
        const int shiftCount = wrapLon ? 3 : 1;

        auto makeVert = [&](Vec2f p, float yOff, uint32_t packedRgb, uint32_t flags, float edgeBlend = 0.0f) noexcept -> eatscharted::ChartVertex {
            const float elev = std::max(0.02f, sampleChartField(p.x, p.y).elevation);
            eatscharted::ChartVertex v{};
            v.pos[0] = p.x;
            v.pos[1] = elev + yOff;
            v.pos[2] = p.y;
            v.sdfCoast = 10.0f;
            v.normal[0] = 0.0f; v.normal[1] = 1.0f; v.normal[2] = 0.0f;
            v.sdfRoad = 100.0f;
            v.sdfRiver = 100.0f;
            v.biomeBlend = edgeBlend;
            v.packedBiomes = packedRgb;
            v.flags = flags;
            return v;
        };

        auto emitQuad = [&](Vec2f c0, Vec2f c1, Vec2f c2, Vec2f c3, float yOff, uint32_t packedRgb, uint32_t flags,
                            float b0 = 0.0f, float b1 = 0.0f, float b2 = 0.0f, float b3 = 0.0f) {
            const auto v0 = makeVert(c0, yOff, packedRgb, flags, b0);
            const auto v1 = makeVert(c1, yOff, packedRgb, flags, b1);
            const auto v2 = makeVert(c2, yOff, packedRgb, flags, b2);
            const auto v3 = makeVert(c3, yOff, packedRgb, flags, b3);
            outVerts.push_back(v0); outVerts.push_back(v1); outVerts.push_back(v2);
            outVerts.push_back(v0); outVerts.push_back(v2); outVerts.push_back(v3);
        };

        // Traditional country-focused map borders: delicate hairline dash-dot + subtle inner tint at macro LODs
        const float visualScale  = std::pow(lodFactor, 0.68f);
        const float subStepLen   = 1.55f * visualScale;
        const float washWidth    = 0.72f * visualScale;
        const float dashPeriod   = 6.4f * visualScale;
        const float dashLen      = 2.35f * visualScale;
        const float dotStart     = 3.85f * visualScale;
        const float dotEnd       = 4.55f * visualScale;
        const float borderHalfW  = 0.13f * visualScale;
        const float washYOff     = 0.040f + (lodFactor - 1.0f) * 0.032f;
        const float borderYOff   = 0.078f + (lodFactor - 1.0f) * 0.050f;
        const bool  drawWash     = (lodFactor >= 1.9f); // Keep close-up city views clean; show soft wash at LOD 1+
        const float segPad       = std::max(2.5f, washWidth + 1.5f);

        for (const auto& ov : empireOverlays_) {
            if (ov.maxZ < minZ - segPad || ov.minZ > maxZ + segPad) {
                continue;
            }
            for (int si = 0; si < shiftCount; ++si) {
                const float shiftX = shifts[si];
                if (ov.maxX + shiftX < minX - segPad || ov.minX + shiftX > maxX + segPad) {
                    continue;
                }

                const size_t n = ov.poly.size();
                float arcAcc = 0.0f;
                for (size_t i = 0; i < n; ++i) {
                    const Vec2f a{ov.poly[i].x + shiftX, ov.poly[i].y};
                    const Vec2f b{ov.poly[(i + 1) % n].x + shiftX, ov.poly[(i + 1) % n].y};
                    const float edgeLen = std::hypot(b.x - a.x, b.y - a.y);
                    if (edgeLen < 0.25f) continue;

                    const float eMinX = std::min(a.x, b.x) - segPad;
                    const float eMaxX = std::max(a.x, b.x) + segPad;
                    const float eMinZ = std::min(a.y, b.y) - segPad;
                    const float eMaxZ = std::max(a.y, b.y) + segPad;
                    if (eMaxX < minX || eMinX > maxX || eMaxZ < minZ || eMinZ > maxZ) {
                        arcAcc += edgeLen;
                        continue;
                    }

                    const Vec2f dir{(b.x - a.x) / edgeLen, (b.y - a.y) / edgeLen};
                    // Inward normal points toward the empire interior
                    const Vec2f inward = ov.ccwWinding ? Vec2f{-dir.y, dir.x} : Vec2f{dir.y, -dir.x};

                    const int subSteps = std::max(1, static_cast<int>(std::ceil(edgeLen / subStepLen)));
                    const float stepLen = edgeLen / static_cast<float>(subSteps);

                    for (int s = 0; s < subSteps; ++s) {
                        const float t0 = static_cast<float>(s) / static_cast<float>(subSteps);
                        const float t1 = static_cast<float>(s + 1) / static_cast<float>(subSteps);
                        const Vec2f p0{a.x + (b.x - a.x) * t0, a.y + (b.y - a.y) * t0};
                        const Vec2f p1{a.x + (b.x - a.x) * t1, a.y + (b.y - a.y) * t1};

                        const float sMinX = std::min(p0.x, p1.x) - segPad;
                        const float sMaxX = std::max(p0.x, p1.x) + segPad;
                        const float sMinZ = std::min(p0.y, p1.y) - segPad;
                        const float sMaxZ = std::max(p0.y, p1.y) + segPad;
                        if (sMaxX < minX || sMinX > maxX || sMaxZ < minZ || sMinZ > maxZ) {
                            continue;
                        }

                        const Vec2f mid{(p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f};
                        const float coastSdf = sampleChartField(mid.x, mid.y).sdfCoast;

                        // 1. Subtle feathered inner tint along empire frontier (macro LOD 1+ only)
                        if (drawWash && coastSdf > -0.25f) {
                            const Vec2f w0 = p0;
                            const Vec2f w1 = p0 + inward * washWidth;
                            const Vec2f w2 = p1 + inward * washWidth;
                            const Vec2f w3 = p1;
                            emitQuad(w0, w1, w2, w3, washYOff, ov.packedRgb,
                                     eatscharted::ChartFlags::IsMapBanner | eatscharted::ChartFlags::IsTerritoryWash,
                                     0.0f, 1.0f, 1.0f, 0.0f);
                        }

                        // 2. Crisp hairline dash-dot frontier over land (suppressed along coastlines)
                        if (coastSdf > 0.35f) {
                            const float segArc = arcAcc + static_cast<float>(s) * stepLen;
                            const float dashPhase = std::fmod(segArc, dashPeriod);
                            const bool isDash = (dashPhase < dashLen);
                            const bool isDot  = (dashPhase >= dotStart && dashPhase < dotEnd);
                            if (isDash || isDot) {
                                const float hw = isDot ? (borderHalfW * 1.15f) : borderHalfW;
                                const Vec2f perp{-dir.y * hw, dir.x * hw};
                                emitQuad(p0 - perp, p0 + perp, p1 + perp, p1 - perp, borderYOff, ov.packedRgb,
                                         eatscharted::ChartFlags::IsMapBanner | eatscharted::ChartFlags::IsTerritoryBorder);
                            }
                        }
                    }
                    arcAcc += edgeLen;
                }
            }
        }
    }

    // 3. Curved white vector river names aligned with each river's direction (LOD 0 & LOD 1 only)
    if (chunkSpan < 256.0f && !riverBanners_.empty()) {
        eatscharted::CartographicPathText::ElevationSampler elevSampler = [this](float x, float z) {
            return sampleChartField(x, z).elevation;
        };
        for (const auto& rb : riverBanners_) {
            if (rb.maxX < minX || rb.minX > maxX || rb.maxZ < minZ || rb.minZ > maxZ) {
                continue;
            }
            auto path = eatscharted::CartographicPathText::generateBezierPath(rb.p0, rb.p1, rb.p2, 48);
            eatscharted::CartographicPathText::emitTextAlongPath(
                rb.text,
                path,
                rb.letterSize,
                elevSampler,
                outVerts,
                minX, maxX, minZ, maxZ,
                /*isWaterTitle=*/true,
                /*isWhiteText=*/true
            );
        }
    }

    // 4. Low-Poly 3D Architectural Miniatures for active historical POIs & Hero Wonders
    if (!activeSnapshot_.activePois.empty()) {
        const auto& proj = atlas_.projection();
        const bool wrapLon = proj.bounds.wrapLongitude && proj.worldWidth > 0.0f;
        const float shifts[3] = {0.0f, -proj.worldWidth, proj.worldWidth};
        const int shiftCount = wrapLon ? 3 : 1;

        const float meshScale = std::pow(lodFactor, 0.36f);
        const bool simplified = (lodFactor >= 3.5f);

        for (const auto& poi : activeSnapshot_.activePois) {
            if (poi.state.tier == SettlementTier::Inactive) continue;
            const float pz = poi.worldPos.y;
            if (pz < minZ || pz >= maxZ) continue;

            for (int si = 0; si < shiftCount; ++si) {
                const float px = poi.worldPos.x + shifts[si];
                if (px < minX || px >= maxX) continue;

                const float baseY = std::max(0.06f, sampleChartField(px, pz).elevation);
                emitPoiLandmarkMesh(outVerts, poi.state, px, baseY, pz, meshScale, poi.seed, simplified);
            }
        }
    }

    // 5. Low-Poly 3D Nature Miniatures (clumped biome groves & faceted coastal/mountain rocks at LOD 0)
    if (chunkSpan <= 40.0f) {
        const auto& proj = atlas_.projection();
        const bool wrapLon = proj.bounds.wrapLongitude && proj.worldWidth > 0.0f;
        const float shifts[3] = {0.0f, -proj.worldWidth, proj.worldWidth};
        const int shiftCount = wrapLon ? 3 : 1;

        std::vector<PoiClearanceZone> clearanceZones;
        clearanceZones.reserve(16);
        constexpr float kClearPad = 14.0f;
        for (const auto& poi : activeSnapshot_.activePois) {
            if (poi.state.tier == SettlementTier::Inactive) continue;
            const float pz = poi.worldPos.y;
            if (pz < minZ - kClearPad || pz > maxZ + kClearPad) continue;
            const auto [fw, fd] = landmarkBaseFootprint(poi.state);
            const float clearR = std::max(fw, fd) * 0.58f + 2.8f;
            for (int si = 0; si < shiftCount; ++si) {
                const float px = poi.worldPos.x + shifts[si];
                if (px >= minX - kClearPad && px <= maxX + kClearPad) {
                    clearanceZones.push_back(PoiClearanceZone{px, pz, clearR});
                }
            }
        }

        emitChunkNatureMeshes(
            outVerts,
            [this](float wx, float wz) {
                NatureContextSample ctx{};
                ctx.chart = sampleChartField(wx, wz);
                const EarthFieldSample earth = atlas_.sampleAt(Vec2f{wx, wz}, currentYear_, &activeSnapshot_.activeMutations);
                ctx.geo = atlas_.projection().worldToLatLon(Vec2f{wx, wz});
                ctx.elevationMeters = earth.elevationMeters;
                ctx.temperature01 = earth.temperature01;
                ctx.moisture01 = earth.moisture01;
                return ctx;
            },
            clearanceZones,
            minX, maxX, minZ, maxZ,
            atlas_.seed()
        );
    }
}

void IncreationSession::rebuildRiverBanners() {
    riverBanners_.clear();
    const auto& rivers = atlas_.rivers();
    if (rivers.empty()) return;

    const auto& proj = atlas_.projection();
    const bool wrapLon = proj.bounds.wrapLongitude && proj.worldWidth > 0.0f;
    const float halfW = proj.worldWidth * 0.5f;
    constexpr float kSeamMirrorMargin = 140.0f;

    // Fold common UTF-8 Latin diacritics into ASCII so vector glyphs render cleanly
    auto sanitizeRiverName = [](const std::string& raw) -> std::string {
        if (raw.empty() || raw == "None" || raw.rfind("river_", 0) == 0) return {};
        std::string out;
        out.reserve(raw.size());
        for (size_t i = 0; i < raw.size(); ++i) {
            const unsigned char c = static_cast<unsigned char>(raw[i]);
            if (c < 128u) {
                if (c >= 32u) out.push_back(static_cast<char>(c));
            } else if (c == 0xC3u && i + 1 < raw.size()) {
                const unsigned char n = static_cast<unsigned char>(raw[++i]);
                if ((n >= 0x80u && n <= 0x85u) || (n >= 0xA0u && n <= 0xA5u)) out.push_back('A');
                else if (n == 0x87u || n == 0xA7u) out.push_back('C');
                else if ((n >= 0x88u && n <= 0x8Bu) || (n >= 0xA8u && n <= 0xABu)) out.push_back('E');
                else if ((n >= 0x8Cu && n <= 0x8Fu) || (n >= 0xACu && n <= 0xAFu)) out.push_back('I');
                else if (n == 0x91u || n == 0xB1u) out.push_back('N');
                else if ((n >= 0x92u && n <= 0x96u) || (n >= 0xB2u && n <= 0xB6u) || n == 0x98u || n == 0xB8u) out.push_back('O');
                else if ((n >= 0x99u && n <= 0x9Cu) || (n >= 0xB9u && n <= 0xBCu)) out.push_back('U');
                else if (n == 0x9Du || n == 0xBDu || n == 0xBFu) out.push_back('Y');
            } else if (c == 0xC4u || c == 0xC5u) {
                if (i + 1 < raw.size()) ++i;
            }
        }
        // Trim leading/trailing spaces
        size_t first = out.find_first_not_of(' ');
        if (first == std::string::npos) return {};
        size_t last = out.find_last_not_of(' ');
        return out.substr(first, last - first + 1);
    };

    struct BestChain {
        float length{0.0f};
        float width{1.5f};
        std::vector<Vec2f> pts;
    };
    std::unordered_map<std::string, BestChain> bestByName;

    auto considerChain = [&](const std::string& cleanName, float width, std::vector<Vec2f>& pts) {
        if (pts.size() < 2) {
            pts.clear();
            return;
        }
        float len = 0.0f;
        for (size_t i = 1; i < pts.size(); ++i) {
            const float dx = pts[i].x - pts[i - 1].x;
            const float dz = pts[i].y - pts[i - 1].y;
            len += std::sqrt(dx * dx + dz * dz);
        }
        auto& best = bestByName[cleanName];
        if (len > best.length) {
            best.length = len;
            best.width = width;
            best.pts = pts;
        }
        pts.clear();
    };

    for (const auto& river : rivers) {
        if (river.waypoints.size() < 2) continue;
        const std::string cleanName = sanitizeRiverName(river.displayName);
        if (cleanName.size() < 2) continue;

        std::vector<Vec2f> chain;
        chain.reserve(river.waypoints.size());
        for (const auto& wp : river.waypoints) {
            const Vec2f p = proj.latLonToWorld(wp);
            if (wrapLon && !chain.empty() && std::abs(p.x - chain.back().x) > halfW) {
                considerChain(cleanName, river.baseWidthMeters, chain);
            }
            chain.push_back(p);
        }
        considerChain(cleanName, river.baseWidthMeters, chain);
    }

    auto emitBanner = [&](const std::string& text, eatscharted::Vec2f p0, eatscharted::Vec2f p1,
                          eatscharted::Vec2f p2, float letterSize) {
        const float pad = letterSize * 2.2f + 2.0f;
        CachedRiverBanner rb{};
        rb.text = text;
        rb.p0 = p0;
        rb.p1 = p1;
        rb.p2 = p2;
        rb.letterSize = letterSize;
        rb.minX = std::min({p0.x, p1.x, p2.x}) - pad;
        rb.maxX = std::max({p0.x, p1.x, p2.x}) + pad;
        rb.minZ = std::min({p0.y, p1.y, p2.y}) - pad;
        rb.maxZ = std::max({p0.y, p1.y, p2.y}) + pad;
        riverBanners_.push_back(std::move(rb));
    };

    for (const auto& [name, chain] : bestByName) {
        if (chain.length < 12.0f || chain.pts.size() < 2) continue;

        std::vector<float> cumDist(chain.pts.size(), 0.0f);
        for (size_t i = 1; i < chain.pts.size(); ++i) {
            const float dx = chain.pts[i].x - chain.pts[i - 1].x;
            const float dz = chain.pts[i].y - chain.pts[i - 1].y;
            cumDist[i] = cumDist[i - 1] + std::sqrt(dx * dx + dz * dz);
        }
        const float totalLen = cumDist.back();

        auto sampleAtDist = [&](float d) -> Vec2f {
            d = std::clamp(d, 0.0f, totalLen);
            auto it = std::lower_bound(cumDist.begin(), cumDist.end(), d);
            if (it == cumDist.begin()) return chain.pts.front();
            if (it == cumDist.end())   return chain.pts.back();
            const size_t idx = static_cast<size_t>(std::distance(cumDist.begin(), it));
            const float d0 = cumDist[idx - 1];
            const float d1 = cumDist[idx];
            const float t = (d1 > d0) ? ((d - d0) / (d1 - d0)) : 0.0f;
            return Vec2f{
                chain.pts[idx - 1].x + (chain.pts[idx].x - chain.pts[idx - 1].x) * t,
                chain.pts[idx - 1].y + (chain.pts[idx].y - chain.pts[idx - 1].y) * t
            };
        };

        const float letterSize = (chain.width >= 2.0f) ? 1.75f : 1.40f;
        const float span = std::min(totalLen * 0.72f,
                                    std::max(10.0f, static_cast<float>(name.size()) * letterSize * 0.92f));

        // Place 1 label on standard rivers, 2-3 spaced labels along very long rivers (Nile, Amazon, Danube, etc.)
        std::vector<float> fracs;
        if (totalLen >= 280.0f) {
            fracs = {0.25f, 0.50f, 0.75f};
        } else if (totalLen >= 140.0f) {
            fracs = {0.33f, 0.67f};
        } else {
            fracs = {0.50f};
        }

        for (float f : fracs) {
            const float centerD = std::clamp(totalLen * f, span * 0.5f, std::max(span * 0.5f, totalLen - span * 0.5f));
            Vec2f a = sampleAtDist(centerD - span * 0.5f);
            Vec2f m = sampleAtDist(centerD);
            Vec2f b = sampleAtDist(centerD + span * 0.5f);

            const float chordDx = b.x - a.x;
            const float chordDz = b.y - a.y;
            const float chordLen = std::sqrt(chordDx * chordDx + chordDz * chordDz);
            if (chordLen < 4.0f) continue;

            // Keep text readable left-to-right (never upside down)
            if (b.x < a.x || (std::abs(b.x - a.x) < 0.25f && b.y < a.y)) {
                std::swap(a, b);
            }

            // Compute smooth quadratic Bezier control point passing near the river midpoint
            const Vec2f mid{(a.x + b.x) * 0.5f, (a.y + b.y) * 0.5f};
            Vec2f off{m.x - mid.x, m.y - mid.y};
            const float offLen = std::sqrt(off.x * off.x + off.y * off.y);
            const float maxOff = chordLen * 0.25f;
            if (offLen > maxOff && offLen > 1e-4f) {
                off.x *= (maxOff / offLen);
                off.y *= (maxOff / offLen);
            }
            const eatscharted::Vec2f p0{a.x, a.y};
            const eatscharted::Vec2f p1{mid.x + off.x * 2.0f, mid.y + off.y * 2.0f};
            const eatscharted::Vec2f p2{b.x, b.y};

            emitBanner(name, p0, p1, p2, letterSize);
            if (wrapLon) {
                if (mid.x < -halfW + kSeamMirrorMargin) {
                    emitBanner(name, {p0.x + proj.worldWidth, p0.y}, {p1.x + proj.worldWidth, p1.y},
                               {p2.x + proj.worldWidth, p2.y}, letterSize);
                } else if (mid.x > halfW - kSeamMirrorMargin) {
                    emitBanner(name, {p0.x - proj.worldWidth, p0.y}, {p1.x - proj.worldWidth, p1.y},
                               {p2.x - proj.worldWidth, p2.y}, letterSize);
                }
            }
        }
    }
}

const TimelineZoomRange& IncreationSession::timelineZoomRange(int idx) noexcept {
    static constexpr TimelineZoomRange kRanges[kTimelineZoomCount] = {
        {"Full Timeline (3000 BCE - 100 CE)", "ALL",        -3000,   100, -960},
        {"Patriarchs & Exodus (2200 - 1200 BCE)", "PATRIARCHS", -2200, -1200, -1446},
        {"Kingdoms & Exile (1050 - 330 BCE)", "KINGDOMS",   -1050,  -330, -960},
        {"1st Century CE (10 BCE - 100 CE)",  "1ST CENT",     -10,   100,   30},
    };
    return kRanges[std::clamp(idx, 0, kTimelineZoomCount - 1)];
}

bool IncreationSession::setTimelineZoomIndex(int idx, eatscharted::ChartWorld& world, bool jumpIfOutOfRange) {
    const int clamped = std::clamp(idx, 0, kTimelineZoomCount - 1);
    timelineZoomIdx_ = clamped;
    const auto& r = timelineZoomRange(clamped);
    if (jumpIfOutOfRange && (currentYear_ < r.minYear || currentYear_ > r.maxYear)) {
        if (setYear(r.defaultJumpYear, world, true)) {
            world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
            return true;
        }
    }
    return false;
}

TimelineBarLayout IncreationSession::computeTimelineLayout(float vpW, float vpH) noexcept {
    TimelineBarLayout l{};
    l.barW = std::min(780.0f, vpW - 40.0f);
    l.barH = 74.0f;
    l.barX = (vpW - l.barW) * 0.5f;
    l.barY = vpH - l.barH - 14.0f;
    l.tabY = l.barY + 8.0f;
    l.tabH = 20.0f;
    l.trackX0 = l.barX + 24.0f;
    l.trackX1 = l.barX + l.barW - 24.0f;
    l.trackY = l.barY + 52.0f;
    return l;
}

bool IncreationSession::isPointInTimelineBar(float x, float y, float vpW, float vpH) noexcept {
    const auto l = computeTimelineLayout(vpW, vpH);
    return x >= l.barX && x <= (l.barX + l.barW) && y >= l.barY && y <= (l.barY + l.barH);
}

int IncreationSession::hitTestTimelineZoomTab(float x, float y, float vpW, float vpH) const noexcept {
    const auto l = computeTimelineLayout(vpW, vpH);
    if (y < l.tabY || y > l.tabY + l.tabH) return -1;
    float curX = l.barX + 132.0f;
    for (int i = 0; i < kTimelineZoomCount; ++i) {
        const float w = eatsbits::ui::glyph::getVectorTextWidth(10.0f, timelineZoomRange(i).shortLabel) + 16.0f;
        if (x >= curX && x <= curX + w) {
            return i;
        }
        curX += w + 6.0f;
    }
    return -1;
}

HistoricalYear IncreationSession::yearFromTimelineX(float x, float vpW, float vpH) const noexcept {
    const auto l = computeTimelineLayout(vpW, vpH);
    const auto& r = timelineZoomRange(timelineZoomIdx_);
    const float span = std::max(1.0f, l.trackX1 - l.trackX0);
    const float t = std::clamp((x - l.trackX0) / span, 0.0f, 1.0f);
    HistoricalYear y = r.minYear + static_cast<HistoricalYear>(
        std::round(t * static_cast<float>(r.maxYear - r.minYear)));
    if (y == 0) y = 1;
    return y;
}

DayNightSliderLayout IncreationSession::computeDayNightSliderLayout(float vpW, float /*vpH*/) noexcept {
    DayNightSliderLayout s{};
    s.panelW = std::min(224.0f, std::max(160.0f, vpW - 32.0f));
    s.panelH = 54.0f;
    s.panelX = 16.0f;
    s.panelY = 66.0f;
    s.trackX0 = s.panelX + 14.0f;
    s.trackX1 = s.panelX + s.panelW - 14.0f;
    s.trackY = s.panelY + 33.0f;
    return s;
}

bool IncreationSession::isPointInDayNightSlider(float x, float y, float vpW, float vpH) noexcept {
    const auto s = computeDayNightSliderLayout(vpW, vpH);
    return x >= s.panelX && x <= (s.panelX + s.panelW) && y >= s.panelY && y <= (s.panelY + s.panelH);
}

float IncreationSession::timeOfDayFromSliderX(float x, float vpW, float vpH) noexcept {
    const auto s = computeDayNightSliderLayout(vpW, vpH);
    const float span = std::max(1.0f, s.trackX1 - s.trackX0);
    return std::clamp((x - s.trackX0) / span, 0.0f, 0.999f);
}

void IncreationSession::cycleTimeOfDayPreset(eatscharted::ChartWorld& world) {
    static constexpr float kPresets[] = {0.50f, 0.75f, 0.00f, 0.25f};
    static constexpr const char* kNames[] = {"NOON (12:00)", "GOLDEN DUSK (18:00)", "STARLIT NIGHT (00:00)", "GOLDEN DAWN (06:00)"};
    const float cur = world.timeOfDay();
    int nextIdx = 0;
    if (cur >= 0.38f && cur < 0.65f) nextIdx = 1;       // Day -> Dusk
    else if (cur >= 0.65f && cur < 0.88f) nextIdx = 2;  // Dusk -> Night
    else if (cur >= 0.88f || cur < 0.15f) nextIdx = 3;  // Night -> Dawn
    else nextIdx = 0;                                    // Dawn -> Noon
    world.setUseDayNightCycle(false);
    world.setTimeOfDay(kPresets[nextIdx]);
    world.triggerLocaleDiscovery(kNames[nextIdx], "Manual Day / Night Lighting (Drag slider or press T)");
    std::cout << "[Increation] Lighting -> " << kNames[nextIdx] << "\n";
}

void IncreationSession::inspectPoiId(const std::string& poiId) {
    for (const auto& poi : activeSnapshot_.activePois) {
        if (poi.id != poiId) continue;
        card_.visible = true;
        card_.poiId = poi.id;
        card_.title = poi.state.name;
        card_.subtitle = poi.state.subtitle + "  (" + formatYear(currentYear_) + ")";
        card_.badge = poi.state.scriptureRef;
        card_.body = poi.state.historicalNote;
        card_.secondary.clear();
        // Attach a related active journey if one passes through this POI
        for (const auto& rt : activeSnapshot_.activeRoutes) {
            if (!rt.isJourney) continue;
            bool touches = (rt.fromPoiId == poi.id || rt.toPoiId == poi.id);
            for (const auto& wp : rt.waypointPoiIds) {
                if (wp == poi.id) touches = true;
            }
            if (touches) {
                card_.secondary = "Journey: " + rt.name;
                break;
            }
        }
        return;
    }
}

void IncreationSession::inspectEvent(const HistoricalEvent& ev) {
    card_.visible = true;
    card_.poiId = ev.poiId;
    card_.title = ev.title;
    card_.subtitle = formatYear(ev.year) + (ev.region.empty() ? "" : "  |  " + ev.region);
    card_.badge = !ev.scriptureRef.empty() ? ev.scriptureRef : (ev.isWorldwide ? "WORLDWIDE CONTEXT" : "HISTORICAL EVENT");
    card_.body = ev.summary;
    card_.secondary.clear();
}

void IncreationSession::inspectJourney(const TradeRouteEdge& route) {
    card_.visible = true;
    card_.poiId = route.fromPoiId;
    card_.title = route.name;
    card_.subtitle = formatYear(route.startYear) + " - " + formatYear(route.endYear);
    card_.badge = !route.scriptureRef.empty() ? route.scriptureRef : "JOURNEY";
    card_.body = route.historicalNote;
    card_.secondary.clear();
}

void IncreationSession::inspectNearestPoiToHero(const eatscharted::ChartWorld& world) {
    const float hx = world.hero().pos.x;
    const float hz = world.hero().pos.z;
    const auto& proj = atlas_.projection();
    float bestD2 = 1e30f;
    std::string bestId;
    for (const auto& poi : activeSnapshot_.activePois) {
        const float dx = proj.wrappedDeltaX(hx, poi.worldPos.x);
        const float dz = poi.worldPos.y - hz;
        const float d2 = dx * dx + dz * dz;
        if (d2 < bestD2) {
            bestD2 = d2;
            bestId = poi.id;
        }
    }
    if (!bestId.empty()) {
        inspectPoiId(bestId);
    }
}

bool IncreationSession::tryInspectMapClick(float mx, float my, float vpW, float vpH, const eatscharted::ChartWorld& world) {
    const auto& cam = world.camera();
    const float fx = cam.target.x - cam.position.x;
    const float fy = cam.target.y - cam.position.y;
    const float fz = cam.target.z - cam.position.z;
    const float fLen = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (fLen < 1e-4f) return false;
    const float fwdX = fx / fLen, fwdY = fy / fLen, fwdZ = fz / fLen;

    // Match Mat4::lookAt left-handed basis: right = normalize(cross(up(0,1,0), forward)) = (fwdZ, 0, -fwdX)
    float rx = fwdZ, ry = 0.0f, rz = -fwdX;
    const float rLen = std::sqrt(rx * rx + rz * rz);
    if (rLen < 1e-4f) return false;
    rx /= rLen; rz /= rLen;

    // up = cross(forward, right)
    const float ux = fwdY * rz - fwdZ * ry;
    const float uy = fwdZ * rx - fwdX * rz;
    const float uz = fwdX * ry - fwdY * rx;

    const float ndcX = (mx / std::max(1.0f, vpW)) * 2.0f - 1.0f;
    const float ndcY = 1.0f - (my / std::max(1.0f, vpH)) * 2.0f;
    const float tanHalfFov = std::tan(cam.fovDegrees * 0.5f * 3.14159265f / 180.0f);
    const float aspect = std::max(0.1f, vpW / std::max(1.0f, vpH));

    float dx = fwdX + rx * (ndcX * aspect * tanHalfFov) + ux * (ndcY * tanHalfFov);
    float dy = fwdY + ry * (ndcX * aspect * tanHalfFov) + uy * (ndcY * tanHalfFov);
    float dz = fwdZ + rz * (ndcX * aspect * tanHalfFov) + uz * (ndcY * tanHalfFov);
    const float dLen = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dLen < 1e-4f) return false;
    dx /= dLen; dy /= dLen; dz /= dLen;

    eatscharted::Vec3f hitPos{};
    const float maxRayDist = std::max(420.0f, cam.position.y * 3.0f);
    const auto hit = world.raycast(cam.position, eatscharted::Vec3f{dx, dy, dz}, maxRayDist);
    if (hit.hit) {
        hitPos = hit.position;
    } else if (std::abs(dy) > 1e-4f) {
        const float tPlane = -cam.position.y / dy;
        if (tPlane <= 0.0f) return false;
        hitPos = eatscharted::Vec3f{cam.position.x + dx * tPlane, 0.0f, cam.position.z + dz * tPlane};
    } else {
        return false;
    }

    // Match closest active POI within generous click radius (scaled by camera altitude)
    const float pickRadius = std::clamp(cam.position.y * 0.16f, 9.0f, 180.0f);
    const auto& proj = atlas_.projection();
    float bestD2 = pickRadius * pickRadius;
    std::string bestId;
    for (const auto& poi : activeSnapshot_.activePois) {
        const float px = proj.wrappedDeltaX(hitPos.x, poi.worldPos.x);
        const float pz = poi.worldPos.y - hitPos.z;
        const float d2 = px * px + pz * pz;
        if (d2 < bestD2) {
            bestD2 = d2;
            bestId = poi.id;
        }
    }
    if (!bestId.empty()) {
        inspectPoiId(bestId);
        return true;
    }
    return false;
}

void IncreationSession::updateMapHover(float mx, float my, float vpW, float vpH, const eatscharted::ChartWorld& world) {
    hoverTooltip_.visible = false;
    if (activeSnapshot_.activePois.empty()) return;

    const auto& cam = world.camera();
    const float fx = cam.target.x - cam.position.x;
    const float fy = cam.target.y - cam.position.y;
    const float fz = cam.target.z - cam.position.z;
    const float fLen = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (fLen < 1e-4f) return;
    const float fwdX = fx / fLen, fwdY = fy / fLen, fwdZ = fz / fLen;

    float rx = fwdZ, ry = 0.0f, rz = -fwdX;
    const float rLen = std::sqrt(rx * rx + rz * rz);
    if (rLen < 1e-4f) return;
    rx /= rLen; rz /= rLen;

    const float ux = fwdY * rz - fwdZ * ry;
    const float uy = fwdZ * rx - fwdX * rz;
    const float uz = fwdX * ry - fwdY * rx;

    const float ndcX = (mx / std::max(1.0f, vpW)) * 2.0f - 1.0f;
    const float ndcY = 1.0f - (my / std::max(1.0f, vpH)) * 2.0f;
    const float tanHalfFov = std::tan(cam.fovDegrees * 0.5f * 3.14159265f / 180.0f);
    const float aspect = std::max(0.1f, vpW / std::max(1.0f, vpH));

    float dx = fwdX + rx * (ndcX * aspect * tanHalfFov) + ux * (ndcY * tanHalfFov);
    float dy = fwdY + ry * (ndcX * aspect * tanHalfFov) + uy * (ndcY * tanHalfFov);
    float dz = fwdZ + rz * (ndcX * aspect * tanHalfFov) + uz * (ndcY * tanHalfFov);
    const float dLen = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dLen < 1e-4f || std::abs(dy) < 1e-4f) return;
    dx /= dLen; dy /= dLen; dz /= dLen;

    // Fast plane hit with 1 elevation refinement step (smooth per-frame hover)
    float tPlane = -cam.position.y / dy;
    if (tPlane <= 0.0f) return;
    float hitX = cam.position.x + dx * tPlane;
    float hitZ = cam.position.z + dz * tPlane;
    const float estElev = std::max(0.0f, sampleChartField(hitX, hitZ).elevation);
    tPlane = (estElev - cam.position.y) / dy;
    if (tPlane > 0.0f) {
        hitX = cam.position.x + dx * tPlane;
        hitZ = cam.position.z + dz * tPlane;
    }

    const float pickRadius = std::clamp(cam.position.y * 0.11f, 5.5f, 95.0f);
    const auto& proj = atlas_.projection();
    float bestD2 = pickRadius * pickRadius;
    const ResolvedPoi* bestPoi = nullptr;
    for (const auto& poi : activeSnapshot_.activePois) {
        const float px = proj.wrappedDeltaX(hitX, poi.worldPos.x);
        const float pz = poi.worldPos.y - hitZ;
        const float d2 = px * px + pz * pz;
        if (d2 < bestD2) {
            bestD2 = d2;
            bestPoi = &poi;
        }
    }
    if (!bestPoi) return;

    hoverTooltip_.visible = true;
    hoverTooltip_.screenX = mx;
    hoverTooltip_.screenY = my;
    hoverTooltip_.title = bestPoi->state.name;
    hoverTooltip_.subtitle = bestPoi->state.subtitle;
    hoverTooltip_.badge = bestPoi->state.scriptureRef;
}

bool IncreationSession::fastTravelToMapClick(float mx, float my, float vpW, float vpH, eatscharted::ChartWorld& world) {
    const auto& cam = world.camera();
    const float fx = cam.target.x - cam.position.x;
    const float fy = cam.target.y - cam.position.y;
    const float fz = cam.target.z - cam.position.z;
    const float fLen = std::sqrt(fx * fx + fy * fy + fz * fz);
    if (fLen < 1e-4f) return false;
    const float fwdX = fx / fLen, fwdY = fy / fLen, fwdZ = fz / fLen;

    // Match Mat4::lookAt left-handed basis: right = normalize(cross(up(0,1,0), forward)) = (fwdZ, 0, -fwdX)
    float rx = fwdZ, ry = 0.0f, rz = -fwdX;
    const float rLen = std::sqrt(rx * rx + rz * rz);
    if (rLen < 1e-4f) return false;
    rx /= rLen; rz /= rLen;

    const float ux = fwdY * rz - fwdZ * ry;
    const float uy = fwdZ * rx - fwdX * rz;
    const float uz = fwdX * ry - fwdY * rx;

    const float ndcX = (mx / std::max(1.0f, vpW)) * 2.0f - 1.0f;
    const float ndcY = 1.0f - (my / std::max(1.0f, vpH)) * 2.0f;
    const float tanHalfFov = std::tan(cam.fovDegrees * 0.5f * 3.14159265f / 180.0f);
    const float aspect = std::max(0.1f, vpW / std::max(1.0f, vpH));

    float dx = fwdX + rx * (ndcX * aspect * tanHalfFov) + ux * (ndcY * tanHalfFov);
    float dy = fwdY + ry * (ndcX * aspect * tanHalfFov) + uy * (ndcY * tanHalfFov);
    float dz = fwdZ + rz * (ndcX * aspect * tanHalfFov) + uz * (ndcY * tanHalfFov);
    const float dLen = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (dLen < 1e-4f) return false;
    dx /= dLen; dy /= dLen; dz /= dLen;

    if (std::abs(dy) < 1e-4f) return false;
    const float tPlane = -cam.position.y / dy;
    if (tPlane <= 0.0f) return false;

    const float hitX = cam.position.x + dx * tPlane;
    const float hitZ = cam.position.z + dz * tPlane;
    const auto s = sampleChartField(hitX, hitZ);
    const float y = std::max(0.15f, s.elevation);
    world.hero().pos = eatscharted::Vec3f{hitX, y, hitZ};
    world.hero().isSailing = (s.sdfCoast < -0.45f);
    enforceWorldBoundsAndWrap(world);
    return true;
}

bool IncreationSession::handleChronicleCardClick(float mx, float my, float vpW, float /*vpH*/) noexcept {
    if (!card_.visible) return false;
    const float cardW = std::min(360.0f, vpW - 32.0f);
    const float cardX = vpW - cardW - 18.0f;
    const float cardY = 18.0f;
    // Close [X] hit box in top-right of card
    if (mx >= cardX + cardW - 30.0f && mx <= cardX + cardW - 6.0f &&
        my >= cardY + 6.0f && my <= cardY + 30.0f) {
        card_.visible = false;
        return true;
    }
    return (mx >= cardX && mx <= cardX + cardW && my >= cardY && my <= cardY + 186.0f);
}

bool IncreationSession::setElevationReliefMode(bool enabled, eatscharted::ChartWorld& world) {
    if (elevationReliefMode_ == enabled) {
        return false;
    }
    elevationReliefMode_ = enabled;
    setYear(currentYear_, world, false, true);
    world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
    world.triggerLocaleDiscovery(
        elevationReliefMode_ ? "ELEVATION RELIEF MAP" : "PARCHMENT WATERCOLOR MAP",
        elevationReliefMode_ ? "Hypsometric Shaded Relief (Press M to toggle)" : "Antique Hand-Inked Chart (Press M to toggle)"
    );
    std::cout << "[Increation] Map Style -> "
              << (elevationReliefMode_ ? "Elevation Shaded Relief" : "Parchment Watercolor") << "\n";
    return true;
}

bool IncreationSession::toggleElevationReliefMode(eatscharted::ChartWorld& world) {
    return setElevationReliefMode(!elevationReliefMode_, world);
}

void IncreationSession::renderTimelineHud(eatsbits::ui::BatchRenderer2D& overlay, float vpW, float vpH, int activeLod, float timeOfDay) const {
    // 0. Manual Day / Night Lighting Slider (top-left antique brass plaque)
    {
        const auto s = computeDayNightSliderLayout(vpW, vpH);
        float t = timeOfDay - std::floor(timeOfDay);
        if (t < 0.0f) t += 1.0f;

        const float dnBoost = dayNightDragging_ ? 1.0f : (dayNightHovered_ ? 0.96f : 0.86f);
        overlay.drawRoundedRect(s.panelX, s.panelY, s.panelW, s.panelH, 7.0f, 0.12f, 0.095f, 0.07f, 0.90f);
        overlay.drawRoundedRectOutline(s.panelX, s.panelY, s.panelW, s.panelH, 7.0f,
                                       0.88f * dnBoost, 0.72f * dnBoost, 0.40f * dnBoost,
                                       0.94f, dayNightDragging_ ? 2.0f : 1.3f);

        const int hour = static_cast<int>(t * 24.0f) % 24;
        const int minute = static_cast<int>(std::fmod(t * 1440.0f, 60.0f));
        const char* periodShort = (t < 0.20f || t >= 0.85f) ? "NIGHT"
                                : (t < 0.32f) ? "DAWN"
                                : (t < 0.68f) ? "DAY"
                                : "DUSK";
        char timeBuf[32];
        std::snprintf(timeBuf, sizeof(timeBuf), "%02d:%02d %s", hour, minute, periodShort);

        eatsbits::ui::glyph::drawVectorText(overlay, s.panelX + 12.0f, s.panelY + 8.0f, 10.5f, "DAY / NIGHT", 0.86f, 0.78f, 0.58f, 0.96f);
        const float tbW = eatsbits::ui::glyph::getVectorTextWidth(10.5f, timeBuf);
        eatsbits::ui::glyph::drawVectorText(overlay, s.panelX + s.panelW - tbW - 12.0f, s.panelY + 8.0f, 10.5f, timeBuf, 0.98f, 0.86f, 0.46f, 1.0f);

        // Sky-cycle segmented track: Night -> Dawn -> Day -> Dusk -> Night
        const float span = s.trackX1 - s.trackX0;
        const float xDawn = s.trackX0 + span * 0.20f;
        const float xDay  = s.trackX0 + span * 0.32f;
        const float xDusk = s.trackX0 + span * 0.68f;
        const float xNgt2 = s.trackX0 + span * 0.85f;
        overlay.drawLine(s.trackX0, s.trackY, xDawn,    s.trackY, 0.24f, 0.32f, 0.58f, 0.92f, 3.5f);
        overlay.drawLine(xDawn,     s.trackY, xDay,     s.trackY, 0.92f, 0.62f, 0.32f, 0.94f, 3.5f);
        overlay.drawLine(xDay,      s.trackY, xDusk,    s.trackY, 0.96f, 0.84f, 0.46f, 0.95f, 3.5f);
        overlay.drawLine(xDusk,     s.trackY, xNgt2,    s.trackY, 0.88f, 0.48f, 0.28f, 0.94f, 3.5f);
        overlay.drawLine(xNgt2,     s.trackY, s.trackX1,s.trackY, 0.24f, 0.32f, 0.58f, 0.92f, 3.5f);

        // 6-hour tick marks & labels (00, 06, 12, 18, 24)
        static constexpr float kTickFracs[] = {0.0f, 0.25f, 0.50f, 0.75f, 1.0f};
        static constexpr const char* kTickLabels[] = {"00", "06", "12", "18", "24"};
        for (int ti = 0; ti < 5; ++ti) {
            const float tx = s.trackX0 + span * kTickFracs[ti];
            overlay.drawLine(tx, s.trackY - 4.0f, tx, s.trackY + 4.0f, 0.72f, 0.64f, 0.48f, 0.75f, 1.2f);
            const float lw = eatsbits::ui::glyph::getVectorTextWidth(8.0f, kTickLabels[ti]);
            const float lx = (ti == 0) ? tx : ((ti == 4) ? (tx - lw) : (tx - lw * 0.5f));
            eatsbits::ui::glyph::drawVectorText(overlay, lx, s.trackY + 7.0f, 8.0f, kTickLabels[ti], 0.70f, 0.64f, 0.52f, 0.85f);
        }

        // Draggable sun/moon diamond knob
        const float knobX = s.trackX0 + t * span;
        const float kSz = dayNightDragging_ ? 7.5f : (dayNightHovered_ ? 6.8f : 6.0f);
        const bool isNight = (t < 0.20f || t >= 0.85f);
        const float kr = isNight ? 0.68f : 1.00f;
        const float kg = isNight ? 0.82f : 0.90f;
        const float kb = isNight ? 1.00f : 0.44f;
        overlay.drawTriangle(knobX, s.trackY - kSz, knobX + kSz * 0.9f, s.trackY, knobX, s.trackY + kSz, kr, kg, kb, 1.0f);
        overlay.drawTriangle(knobX, s.trackY - kSz, knobX, s.trackY + kSz, knobX - kSz * 0.9f, s.trackY, kr, kg, kb, 1.0f);
    }

    const auto l = computeTimelineLayout(vpW, vpH);
    const auto& range = timelineZoomRange(timelineZoomIdx_);

    // 1. Contemporaneous Worldwide Context Ticker (sits cleanly above the timeline bar)
    const HistoricalEvent* worldEv = nullptr;
    for (const auto& ev : activeSnapshot_.activeEvents) {
        if (ev.isWorldwide) {
            worldEv = &ev;
            break;
        }
    }
    if (worldEv != nullptr) {
        const std::string ticker = "WORLDWIDE (" + worldEv->region + "): " + worldEv->title;
        const float tw = std::min(l.barW, eatsbits::ui::glyph::getVectorTextWidth(11.0f, ticker) + 28.0f);
        const float tx = (vpW - tw) * 0.5f;
        const float ty = l.barY - 26.0f;
        overlay.drawRoundedRect(tx, ty, tw, 22.0f, 6.0f, 0.09f, 0.14f, 0.16f, 0.88f);
        overlay.drawRoundedRectOutline(tx, ty, tw, 22.0f, 6.0f, 0.44f, 0.78f, 0.82f, 0.85f, 1.2f);
        eatsbits::ui::glyph::drawVectorText(overlay, tx + 12.0f, ty + 5.0f, 11.0f, ticker, 0.80f, 0.94f, 0.96f, 0.96f);
    }

    // 2. Warm antique vellum/espresso timeline plaque
    const float borderBoost = timelineDragging_ ? 1.0f : (timelineHovered_ ? 0.96f : 0.88f);
    overlay.drawRoundedRect(l.barX, l.barY, l.barW, l.barH, 8.0f, 0.12f, 0.095f, 0.07f, 0.92f);
    overlay.drawRoundedRectOutline(l.barX, l.barY, l.barW, l.barH, 8.0f,
                                   0.88f * borderBoost, 0.72f * borderBoost, 0.40f * borderBoost,
                                   0.95f, timelineDragging_ ? 2.2f : 1.5f);

    // Year title on the left
    const std::string yearLabel = formatYear(currentYear_);
    eatsbits::ui::glyph::drawVectorText(overlay, l.barX + 16.0f, l.barY + 9.0f, 16.5f, yearLabel, 0.98f, 0.85f, 0.45f, 1.0f);

    // Era Zoom Focus Tabs
    float tabX = l.barX + 132.0f;
    for (int i = 0; i < kTimelineZoomCount; ++i) {
        const bool active = (i == timelineZoomIdx_);
        const char* lbl = timelineZoomRange(i).shortLabel;
        const float w = eatsbits::ui::glyph::getVectorTextWidth(10.0f, lbl) + 16.0f;
        overlay.drawRoundedRect(tabX, l.tabY, w, l.tabH, 4.0f,
                                active ? 0.48f : 0.18f,
                                active ? 0.36f : 0.14f,
                                active ? 0.18f : 0.10f, 0.94f);
        overlay.drawRoundedRectOutline(tabX, l.tabY, w, l.tabH, 4.0f,
                                       active ? 0.98f : 0.56f,
                                       active ? 0.84f : 0.46f,
                                       active ? 0.44f : 0.30f, 0.90f, active ? 1.4f : 1.0f);
        eatsbits::ui::glyph::drawVectorText(overlay, tabX + 8.0f, l.tabY + 5.0f, 10.0f, lbl,
                                            active ? 1.0f : 0.82f,
                                            active ? 0.94f : 0.76f,
                                            active ? 0.72f : 0.62f, 0.98f);
        tabX += w + 6.0f;
    }

    // Controls hint + active Multi-LOD scale badge on the right
    const std::string hint = std::string("[") + eatscharted::ChartWorld::lodTierName(activeLod) + "] " +
                             "B: Borders | R: Regions | M: " +
                             (elevationReliefMode_ ? "Relief" : "Parchment") +
                             " | Shift+Click: Go";
    const float hintW = eatsbits::ui::glyph::getVectorTextWidth(9.8f, hint);
    if (tabX + hintW + 16.0f < l.barX + l.barW) {
        eatsbits::ui::glyph::drawVectorText(overlay, l.barX + l.barW - hintW - 14.0f, l.barY + 12.0f, 9.8f, hint, 0.78f, 0.72f, 0.58f, 0.90f);
    }

    // Timeline track for active zoom range
    overlay.drawLine(l.trackX0, l.trackY, l.trackX1, l.trackY, 0.58f, 0.48f, 0.32f, 0.85f, 3.0f);

    auto yearToX = [&l, &range](HistoricalYear y) noexcept -> float {
        const float span = static_cast<float>(std::max<HistoricalYear>(1, range.maxYear - range.minYear));
        const float t = std::clamp(static_cast<float>(y - range.minYear) / span, 0.0f, 1.0f);
        return l.trackX0 + t * (l.trackX1 - l.trackX0);
    };

    // Event pips along the timeline track (gold = Biblical/Near East, teal = Worldwide)
    for (const auto& ev : chronicle_.events()) {
        if (ev.year < range.minYear || ev.year > range.maxYear) continue;
        const float ex = yearToX(ev.year);
        if (ev.isWorldwide) {
            overlay.drawLine(ex, l.trackY - 6.0f, ex, l.trackY + 6.0f, 0.46f, 0.82f, 0.86f, 0.92f, 2.0f);
        } else {
            overlay.drawLine(ex, l.trackY - 5.0f, ex, l.trackY + 5.0f, 0.92f, 0.76f, 0.40f, 0.88f, 1.6f);
        }
    }

    // Min / Max range labels at ends of track
    eatsbits::ui::glyph::drawVectorText(overlay, l.trackX0, l.trackY + 8.0f, 9.0f, formatYear(range.minYear), 0.72f, 0.66f, 0.54f, 0.85f);
    const std::string maxLbl = formatYear(range.maxYear);
    const float maxLblW = eatsbits::ui::glyph::getVectorTextWidth(9.0f, maxLbl);
    eatsbits::ui::glyph::drawVectorText(overlay, l.trackX1 - maxLblW, l.trackY + 8.0f, 9.0f, maxLbl, 0.72f, 0.66f, 0.54f, 0.85f);

    // Active golden timeline cursor diamond
    const float curX = yearToX(currentYear_);
    const float dSz = timelineDragging_ ? 8.5f : (timelineHovered_ ? 7.5f : 6.5f);
    overlay.drawLine(l.trackX0, l.trackY, curX, l.trackY, 0.95f, 0.78f, 0.34f, 0.95f, 3.5f);
    overlay.drawTriangle(curX, l.trackY - dSz, curX + dSz * 0.9f, l.trackY, curX, l.trackY + dSz, 1.0f, 0.90f, 0.44f, 1.0f);
    overlay.drawTriangle(curX, l.trackY - dSz, curX, l.trackY + dSz, curX - dSz * 0.9f, l.trackY, 1.0f, 0.90f, 0.44f, 1.0f);

    // 3. Click-to-Inspect Chronicle Card (top-right antique parchment card)
    if (card_.visible) {
        const float cardW = std::min(360.0f, vpW - 32.0f);
        const float cardX = vpW - cardW - 18.0f;
        const float cardY = 18.0f;

        // Simple word-wrap for body text
        std::vector<std::string> lines;
        const float maxLineW = cardW - 28.0f;
        std::string currentLine;
        size_t pos = 0;
        while (pos < card_.body.size()) {
            size_t nextSp = card_.body.find(' ', pos);
            if (nextSp == std::string::npos) nextSp = card_.body.size();
            const std::string word = card_.body.substr(pos, nextSp - pos);
            const std::string candidate = currentLine.empty() ? word : (currentLine + " " + word);
            if (!currentLine.empty() && eatsbits::ui::glyph::getVectorTextWidth(11.0f, candidate) > maxLineW) {
                lines.push_back(currentLine);
                currentLine = word;
            } else {
                currentLine = candidate;
            }
            pos = (nextSp < card_.body.size()) ? (nextSp + 1) : nextSp;
        }
        if (!currentLine.empty()) lines.push_back(currentLine);
        if (lines.size() > 5) lines.resize(5);

        const float cardH = 84.0f + static_cast<float>(lines.size()) * 16.0f + (card_.secondary.empty() ? 0.0f : 22.0f);
        overlay.drawRoundedRect(cardX, cardY, cardW, cardH, 8.0f, 0.11f, 0.088f, 0.065f, 0.94f);
        overlay.drawRoundedRectOutline(cardX, cardY, cardW, cardH, 8.0f, 0.90f, 0.74f, 0.40f, 0.96f, 1.6f);

        // Title & Close [X]
        eatsbits::ui::glyph::drawVectorText(overlay, cardX + 14.0f, cardY + 12.0f, 15.0f, card_.title, 0.99f, 0.88f, 0.50f, 1.0f);
        eatsbits::ui::glyph::drawVectorText(overlay, cardX + cardW - 22.0f, cardY + 11.0f, 13.0f, "X", 0.82f, 0.72f, 0.56f, 0.92f);

        // Subtitle
        eatsbits::ui::glyph::drawVectorText(overlay, cardX + 14.0f, cardY + 32.0f, 11.0f, card_.subtitle, 0.86f, 0.80f, 0.66f, 0.95f);

        // Scripture / Era Badge
        float bodyY = cardY + 54.0f;
        if (!card_.badge.empty()) {
            const float bw = std::min(cardW - 28.0f, eatsbits::ui::glyph::getVectorTextWidth(10.5f, card_.badge) + 16.0f);
            overlay.drawRoundedRect(cardX + 14.0f, cardY + 49.0f, bw, 18.0f, 4.0f, 0.34f, 0.25f, 0.13f, 0.92f);
            eatsbits::ui::glyph::drawVectorText(overlay, cardX + 22.0f, cardY + 53.0f, 10.5f, card_.badge, 1.0f, 0.86f, 0.44f, 1.0f);
            bodyY = cardY + 74.0f;
        }

        // Wrapped historical note
        for (size_t i = 0; i < lines.size(); ++i) {
            eatsbits::ui::glyph::drawVectorText(overlay, cardX + 14.0f, bodyY + static_cast<float>(i) * 16.0f,
                                                11.0f, lines[i], 0.92f, 0.88f, 0.78f, 0.95f);
        }

        if (!card_.secondary.empty()) {
            const float secY = bodyY + static_cast<float>(lines.size()) * 16.0f + 4.0f;
            eatsbits::ui::glyph::drawVectorText(overlay, cardX + 14.0f, secY, 10.5f, card_.secondary, 0.68f, 0.88f, 0.76f, 0.95f);
        }
    }

    // 4. Hover-to-Reveal Locale Tooltip (crisp 2D callout for dense/populated areas)
    if (hoverTooltip_.visible && !hoverTooltip_.title.empty()) {
        const float titleW = eatsbits::ui::glyph::getVectorTextWidth(13.0f, hoverTooltip_.title);
        const float subW   = hoverTooltip_.subtitle.empty() ? 0.0f : eatsbits::ui::glyph::getVectorTextWidth(10.0f, hoverTooltip_.subtitle);
        const float badgeW = hoverTooltip_.badge.empty() ? 0.0f : eatsbits::ui::glyph::getVectorTextWidth(9.5f, hoverTooltip_.badge);
        const float tipW   = std::clamp(std::max({titleW, subW, badgeW, 96.0f}) + 22.0f, 128.0f, 320.0f);
        const bool hasSub  = !hoverTooltip_.subtitle.empty();
        const bool hasBadge = !hoverTooltip_.badge.empty();
        const float tipH   = 28.0f + (hasSub ? 15.0f : 0.0f) + (hasBadge ? 15.0f : 0.0f) + 12.0f;

        float tx = hoverTooltip_.screenX + 16.0f;
        float ty = hoverTooltip_.screenY - tipH - 10.0f;
        if (tx + tipW > vpW - 12.0f) tx = hoverTooltip_.screenX - tipW - 14.0f;
        if (ty < 12.0f) ty = hoverTooltip_.screenY + 18.0f;
        tx = std::clamp(tx, 10.0f, std::max(10.0f, vpW - tipW - 10.0f));
        ty = std::clamp(ty, 10.0f, std::max(10.0f, vpH - tipH - 10.0f));

        overlay.drawRoundedRect(tx, ty, tipW, tipH, 6.0f, 0.10f, 0.082f, 0.060f, 0.94f);
        overlay.drawRoundedRectOutline(tx, ty, tipW, tipH, 6.0f, 0.92f, 0.76f, 0.42f, 0.95f, 1.3f);

        float curY = ty + 8.0f;
        eatsbits::ui::glyph::drawVectorText(overlay, tx + 10.0f, curY, 13.0f, hoverTooltip_.title, 0.99f, 0.89f, 0.52f, 1.0f);
        curY += 17.0f;
        if (hasSub) {
            eatsbits::ui::glyph::drawVectorText(overlay, tx + 10.0f, curY, 10.0f, hoverTooltip_.subtitle, 0.88f, 0.82f, 0.68f, 0.94f);
            curY += 15.0f;
        }
        if (hasBadge) {
            eatsbits::ui::glyph::drawVectorText(overlay, tx + 10.0f, curY, 9.5f, hoverTooltip_.badge, 0.96f, 0.80f, 0.42f, 0.95f);
            curY += 14.0f;
        }
        eatsbits::ui::glyph::drawVectorText(overlay, tx + 10.0f, curY, 8.8f, "Click to inspect", 0.66f, 0.62f, 0.52f, 0.85f);
    }
}

eatscharted::ChartFieldSample IncreationSession::sampleChartField(float wx, float wz) const noexcept {
    const EarthFieldSample earth = atlas_.sampleAt(Vec2f{wx, wz}, currentYear_, &activeSnapshot_.activeMutations);

    eatscharted::ChartFieldSample out{};
    out.elevation = earth.elevation;
    out.sdfCoast = earth.sdfCoast;
    out.sdfRiver = earth.sdfRiver;
    out.riverWidth = earth.riverWidth;
    out.biomePrimary = static_cast<eatscharted::BiomeId>(earth.biome);
    out.biomeSecondary = out.biomePrimary;
    out.biomeBlend = 0.0f;
    out.flags = (earth.sdfCoast <= 0.0f) ? eatscharted::ChartFlags::IsWater : eatscharted::ChartFlags::None;

    if (elevationReliefMode_) {
        out.flags |= eatscharted::ChartFlags::IsElevationRelief;
        // Encode smooth climate aridity (0 = fertile green, 1 = desert sand) into vs_world's aridFactor
        // so deserts & fertile valleys blend organically across the hypsometric relief ramp.
        if (earth.sdfCoast > 0.0f &&
            earth.biome != BiomeId::GlacialIce &&
            earth.biome != BiomeId::SnowyTundra &&
            earth.biome != BiomeId::CalamityBlight) {
            const float aridT = std::clamp((0.46f - earth.moisture01) / (0.46f - 0.16f), 0.0f, 1.0f);
            out.biomePrimary = eatscharted::BiomeId::LushMeadow;
            out.biomeSecondary = eatscharted::BiomeId::AridSteppe;
            out.biomeBlend = aridT * aridT * (3.0f - 2.0f * aridT);
        }
    }

    // Evaluate distance to active trade routes (with wrap-aware global & per-segment AABB early-out)
    float bestRoadDistSq = 12.0f * 12.0f;
    float bestRoadArc = 0.0f;
    bool hitRoad = false;
    const auto& proj = atlas_.projection();
    const float sampleX = proj.bounds.wrapLongitude ? proj.wrapWorldX(wx) : wx;
    if (!tradeSegments_.empty() &&
        sampleX >= tradeMinX_ - 12.0f && sampleX <= tradeMaxX_ + 12.0f &&
        wz >= tradeMinZ_ - 12.0f && wz <= tradeMaxZ_ + 12.0f) {
        for (const auto& seg : tradeSegments_) {
            const float pad = std::sqrt(bestRoadDistSq);
            if (sampleX < std::min(seg.p0.x, seg.p1.x) - pad || sampleX > std::max(seg.p0.x, seg.p1.x) + pad ||
                wz < std::min(seg.p0.y, seg.p1.y) - pad || wz > std::max(seg.p0.y, seg.p1.y) + pad) {
                continue;
            }
            const float dx = seg.p1.x - seg.p0.x;
            const float dz = seg.p1.y - seg.p0.y;
            const float lenSq = dx * dx + dz * dz;
            float t = 0.0f;
            if (lenSq > 1e-5f) {
                t = std::clamp(((sampleX - seg.p0.x) * dx + (wz - seg.p0.y) * dz) / lenSq, 0.0f, 1.0f);
            }
            const float qx = seg.p0.x + dx * t;
            const float qz = seg.p0.y + dz * t;
            const float dSq = (sampleX - qx) * (sampleX - qx) + (wz - qz) * (wz - qz);
            if (dSq < bestRoadDistSq) {
                bestRoadDistSq = dSq;
                bestRoadArc = seg.arcStart + t * std::sqrt(lenSq);
                hitRoad = true;
            }
        }
    }
    out.sdfRoad = hitRoad ? std::sqrt(bestRoadDistSq) : 100.0f;
    out.roadArc = bestRoadArc;
    return out;
}

void IncreationSession::registerScriptBindings(eatscharted::ChartScriptEngine& scriptEngine,
                                               eatscharted::ChartWorld& world) {
    using eatsbits::eatscript::Value;
    using eatsbits::eatscript::resolveArg;

    auto& eval = scriptEngine.evaluator();

    std::map<std::string, Value> earthObj;
    earthObj["name"] = Value("IncreationEarthAtlas");
    eval.setVariable("earth", Value(earthObj));

    std::map<std::string, Value> historyObj;
    historyObj["name"] = Value("IncreationHistoryChronicle");
    eval.setVariable("history", Value(historyObj));

    eval.registerMemberFunction("earth", "configure_region", [this, &world](const auto& args, const auto& kwargs) -> Value {
        std::string name = resolveArg(args, kwargs, 0, "name", Value("Full Earth")).asString();
        double minLat = resolveArg(args, kwargs, 1, "min_lat", Value(-90.0)).asNumber();
        double maxLat = resolveArg(args, kwargs, 2, "max_lat", Value(90.0)).asNumber();
        double minLon = resolveArg(args, kwargs, 3, "min_lon", Value(-180.0)).asNumber();
        double maxLon = resolveArg(args, kwargs, 4, "max_lon", Value(180.0)).asNumber();
        float worldW  = static_cast<float>(resolveArg(args, kwargs, 5, "world_width", Value(8192.0)).asNumber());
        float worldH  = static_cast<float>(resolveArg(args, kwargs, 6, "world_height", Value(4096.0)).asNumber());
        uint32_t seed = static_cast<uint32_t>(resolveArg(args, kwargs, 7, "seed", Value(3000)).asInt());
        const bool defaultWrap = (maxLon - minLon) >= 359.0;
        const bool wrapLon = resolveArg(args, kwargs, 8, "wrap_lon", Value(defaultWrap)).asNumber() != 0.0;

        GeoBounds bounds{minLat, maxLat, minLon, maxLon, wrapLon};
        configureRegion(name, bounds, worldW, worldH, seed);
        bindToWorld(world);
        return Value(true);
    });

    eval.registerMemberFunction("earth", "set_hero_latlon", [this, &world](const auto& args, const auto& kwargs) -> Value {
        double lat = resolveArg(args, kwargs, 0, "lat", Value(41.9028)).asNumber();
        double lon = resolveArg(args, kwargs, 1, "lon", Value(12.4964)).asNumber();
        setHeroLatLon(LatLon{lat, lon}, world);
        return Value(true);
    });

    eval.registerMemberFunction("earth", "load_dem", [this, &world](const auto& args, const auto& kwargs) -> Value {
        std::string path = resolveArg(args, kwargs, 0, "path", Value("data/mediterranean.dem16")).asString();
        std::string err;
        if (!loadDem(path, world, &err)) {
            std::cout << "[Increation] DEM pack not loaded ('" << path << "'): using built-in fallback.\n";
            return Value(false);
        }
        std::cout << "[Increation] Loaded binary DEM pack: " << path << "\n";
        return Value(true);
    });

    eval.registerMemberFunction("earth", "load_climate", [this, &world](const auto& args, const auto& kwargs) -> Value {
        std::string path = resolveArg(args, kwargs, 0, "path", Value("data/mediterranean.clim")).asString();
        std::string err;
        if (!loadClimate(path, world, &err)) {
            std::cout << "[Increation] Climate pack not loaded ('" << path << "'): using built-in fallback.\n";
            return Value(false);
        }
        std::cout << "[Increation] Loaded binary climate pack: " << path << "\n";
        return Value(true);
    });

    eval.registerMemberFunction("earth", "load_rivers", [this, &world](const auto& args, const auto& kwargs) -> Value {
        std::string path = resolveArg(args, kwargs, 0, "path", Value("data/mediterranean.rivers")).asString();
        std::string err;
        if (!loadRivers(path, world, &err)) {
            std::cout << "[Increation] Rivers pack not loaded ('" << path << "'): using built-in fallback.\n";
            return Value(false);
        }
        std::cout << "[Increation] Loaded binary rivers pack: " << path << "\n";
        return Value(true);
    });

    eval.registerMemberFunction("history", "load_chronicle", [this](const auto& args, const auto& kwargs) -> Value {
        std::string path = resolveArg(args, kwargs, 0, "path", Value("data/mediterranean_chronicle.json")).asString();
        std::string err;
        if (!loadChronicle(path, &err)) {
            std::cerr << "[Increation] Failed to load chronicle '" << path << "': " << err << "\n";
            return Value(false);
        }
        std::cout << "[Increation] Loaded chronicle '" << path << "' ("
                  << chronicle_.poiCount() << " POIs, "
                  << chronicle_.routeCount() << " routes, "
                  << chronicle_.empireCount() << " empires)\n";
        return Value(true);
    });

    eval.registerMemberFunction("history", "set_year", [this, &world](const auto& args, const auto& kwargs) -> Value {
        HistoricalYear year = static_cast<HistoricalYear>(resolveArg(args, kwargs, 0, "year", Value(117)).asInt());
        setYear(year, world, false);
        return Value(true);
    });

    eval.registerMemberFunction("history", "get_year", [this](const auto&, const auto&) -> Value {
        return Value(static_cast<int>(currentYear_));
    });

    eval.registerMemberFunction("chart", "trigger_discovery", [&world](const auto& args, const auto& kwargs) -> Value {
        std::string title = resolveArg(args, kwargs, 0, "title", Value("")).asString();
        std::string subtitle = resolveArg(args, kwargs, 1, "subtitle", Value("")).asString();
        world.triggerLocaleDiscovery(title, subtitle);
        return Value(true);
    });
}

} // namespace increation
