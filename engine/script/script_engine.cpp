#include "script/script_engine.hpp"

#include <eatsbits/eatscript/stdlib.hpp>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

namespace increation {

namespace fs = std::filesystem;
using eatsbits::eatscript::Value;
using eatsbits::eatscript::resolveArg;

void ScriptEngine::bind(const ScriptHostContext& ctx) {
    ctx_ = ctx;
}

std::string ScriptEngine::resolvePath(const std::string& rawPath) const {
    if (rawPath.empty()) return rawPath;
    fs::path p(rawPath);
    if (p.is_absolute() || fs::exists(p)) return p.string();
    if (!ctx_.repoRoot.empty()) {
        fs::path candidate = fs::path(ctx_.repoRoot) / p;
        if (fs::exists(candidate)) return candidate.string();
    }
    return rawPath;
}

double ScriptEngine::computeAutoGlobeBlend(double altitudeM) {
    const double t = std::clamp(
        (altitudeM - MapController::kGlobeBlendStartM) /
            (MapController::kGlobeBlendEndM - MapController::kGlobeBlendStartM),
        0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

std::array<float, 3> ScriptEngine::parseHexColor(const std::string& hex,
                                                 const std::array<float, 3>& fallback) {
    if (hex.size() == 7 && hex[0] == '#') {
        try {
            unsigned int v = std::stoul(hex.substr(1), nullptr, 16);
            return {
                static_cast<float>((v >> 16) & 0xFFu) / 255.0f,
                static_cast<float>((v >> 8) & 0xFFu) / 255.0f,
                static_cast<float>(v & 0xFFu) / 255.0f
            };
        } catch (...) {
        }
    }
    return fallback;
}

std::array<float, 3> ScriptEngine::brightenColor(const std::array<float, 3>& rgb) {
    return {
        std::min(1.0f, rgb[0] * 0.72f + 0.35f),
        std::min(1.0f, rgb[1] * 0.72f + 0.35f),
        std::min(1.0f, rgb[2] * 0.72f + 0.35f)
    };
}

std::vector<GeoPoint> ScriptEngine::parseGeoPoints(const Value& val) const {
    std::vector<GeoPoint> pts;
    if (!val.isList()) return pts;
    for (const auto& item : val.asList()) {
        if (item.isList()) {
            const auto& pair = item.asList();
            if (pair.size() >= 2) {
                pts.push_back({pair[0].asNumber(), pair[1].asNumber()});
            }
        } else if (item.isDict()) {
            pts.push_back({item.get("lat").asNumber(), item.get("lon").asNumber()});
        } else if (item.isString() && ctx_.bridge && ctx_.bridge->isLoaded()) {
            const std::string& id = item.asString();
            for (const auto& poi : ctx_.bridge->chronicle().pois()) {
                if (poi.id == id) {
                    pts.push_back({poi.location.latDeg, poi.location.lonDeg});
                    break;
                }
            }
        }
    }
    return pts;
}

Value ScriptEngine::poiToDict(const HistoricalPoi& poi, const PoiKeyframe& kf) const {
    std::map<std::string, Value> d;
    d["id"] = Value(poi.id);
    d["name"] = Value(kf.name);
    d["subtitle"] = Value(kf.subtitle);
    d["lat"] = Value(poi.location.latDeg);
    d["lon"] = Value(poi.location.lonDeg);
    d["year"] = Value(static_cast<int>(kf.year));
    d["scripture_ref"] = Value(kf.scriptureRef);
    d["note"] = Value(kf.historicalNote);
    return Value(std::move(d));
}

void ScriptEngine::resetStoryBuilder() {
    cursorSec_ = 0.0;
    lastCam_ = CameraState{};
    hasLastCam_ = false;
    lastYear_ = ctx_.bridge ? ctx_.bridge->currentYear() : -960;
    hasStoryContent_ = false;
    autoRouteCounter_ = 0;

    if (ctx_.timeline) {
        ctx_.timeline->beats.clear();
        ctx_.timeline->cameraTrack.clear();
        ctx_.timeline->yearTrack.clear();
        ctx_.timeline->routes.clear();
        ctx_.timeline->labels.clear();
        ctx_.timeline->cards.clear();
        ctx_.timeline->pausePoints.clear();
        ctx_.timeline->crossSection = {};
        ctx_.timeline->totalDurationSec = 0.0;
    }
}

void ScriptEngine::finalizeTimeline() {
    if (!ctx_.timeline) return;
    Timeline& tl = *ctx_.timeline;

    std::stable_sort(tl.cameraTrack.begin(), tl.cameraTrack.end(),
                     [](const CameraKeyframe& a, const CameraKeyframe& b) { return a.timeSec < b.timeSec; });
    {
        std::vector<CameraKeyframe> dedup;
        dedup.reserve(tl.cameraTrack.size());
        for (const auto& kf : tl.cameraTrack) {
            if (!dedup.empty() && std::abs(dedup.back().timeSec - kf.timeSec) < 1e-4) {
                dedup.back() = kf;
            } else {
                dedup.push_back(kf);
            }
        }
        tl.cameraTrack = std::move(dedup);
    }

    std::stable_sort(tl.yearTrack.begin(), tl.yearTrack.end(),
                     [](const YearKeyframe& a, const YearKeyframe& b) { return a.timeSec < b.timeSec; });
    {
        std::vector<YearKeyframe> dedup;
        dedup.reserve(tl.yearTrack.size());
        for (const auto& kf : tl.yearTrack) {
            if (!dedup.empty() && std::abs(dedup.back().timeSec - kf.timeSec) < 1e-4) {
                dedup.back() = kf;
            } else {
                dedup.push_back(kf);
            }
        }
        tl.yearTrack = std::move(dedup);
    }

    std::stable_sort(tl.pausePoints.begin(), tl.pausePoints.end(),
                     [](const TimelinePausePoint& a, const TimelinePausePoint& b) { return a.timeSec < b.timeSec; });

    double maxEnd = cursorSec_;
    for (const auto& kf : tl.cameraTrack) maxEnd = std::max(maxEnd, kf.timeSec);
    for (const auto& r : tl.routes) maxEnd = std::max(maxEnd, r.revealEndSec);
    for (const auto& b : tl.beats) maxEnd = std::max(maxEnd, b.startSec + b.speechSec + b.padSec);
    for (const auto& c : tl.cards) maxEnd = std::max(maxEnd, c.endSec);
    for (const auto& p : tl.pausePoints) maxEnd = std::max(maxEnd, p.timeSec + 0.5);
    if (tl.crossSection.enabled) maxEnd = std::max(maxEnd, tl.crossSection.endSec);

    if (!tl.yearTrack.empty()) {
        tl.defaultYear = tl.yearTrack.front().year;
    }
    tl.totalDurationSec = std::max(1.0, maxEnd);
}

void ScriptEngine::registerApi() {
    eval_ = eatsbits::eatscript::Evaluator();
    eatsbits::eatscript::registerStandardLibrary(eval_);

    // =========================================================================
    // 1. chronicle.* — Historical database queries & visibility
    // =========================================================================
    eval_.registerMemberFunction("chronicle", "load", [this](const auto& args, const auto& kwargs) -> Value {
        const std::string raw = resolveArg(args, kwargs, 0, "path").asString();
        const std::string resolved = resolvePath(raw);
        if (ctx_.timeline) ctx_.timeline->chroniclePath = resolved;
        if (!ctx_.bridge) return Value(false);
        std::string err;
        const bool ok = ctx_.bridge->loadChronicle(resolved, &err);
        if (!ok && !err.empty()) {
            std::cerr << "[Eatscript] chronicle.load error: " << err << "\n";
        }
        if (ok && ctx_.onChronicleDirty) ctx_.onChronicleDirty();
        return Value(ok);
    });

    eval_.registerMemberFunction("chronicle", "set_year", [this](const auto& args, const auto& kwargs) -> Value {
        const int32_t yr = static_cast<int32_t>(resolveArg(args, kwargs, 0, "year", Value(-960)).asInt());
        lastYear_ = yr;
        if (ctx_.bridge) {
            ctx_.bridge->setYear(yr, true);
            if (ctx_.onChronicleDirty) ctx_.onChronicleDirty();
        }
        return Value(static_cast<int>(yr));
    });

    eval_.registerMemberFunction("chronicle", "year", [this](const auto&, const auto&) -> Value {
        return Value(static_cast<int>(ctx_.bridge ? ctx_.bridge->currentYear() : lastYear_));
    });

    eval_.registerMemberFunction("chronicle", "poi", [this](const auto& args, const auto& kwargs) -> Value {
        if (!ctx_.bridge || !ctx_.bridge->isLoaded()) return Value();
        const std::string id = resolveArg(args, kwargs, 0, "id").asString();
        const int32_t yr = static_cast<int32_t>(
            resolveArg(args, kwargs, 1, "year", Value(static_cast<int>(ctx_.bridge->currentYear()))).asInt());
        for (const auto& poi : ctx_.bridge->chronicle().pois()) {
            if (poi.id == id) {
                if (auto kf = poi.evaluateAt(yr)) {
                    return poiToDict(poi, *kf);
                }
                // Fallback to first keyframe if queried before founding
                if (!poi.keyframes.empty()) {
                    return poiToDict(poi, poi.keyframes.front());
                }
            }
        }
        return Value();
    });

    eval_.registerMemberFunction("chronicle", "pois", [this](const auto&, const auto&) -> Value {
        std::vector<Value> list;
        if (!ctx_.bridge || !ctx_.bridge->isLoaded()) return Value(std::move(list));
        const int32_t yr = ctx_.bridge->currentYear();
        for (const auto& poi : ctx_.bridge->chronicle().pois()) {
            if (auto kf = poi.evaluateAt(yr)) {
                list.push_back(poiToDict(poi, *kf));
            }
        }
        return Value(std::move(list));
    });

    eval_.registerMemberFunction("chronicle", "events", [this](const auto& args, const auto& kwargs) -> Value {
        std::vector<Value> list;
        if (!ctx_.bridge || !ctx_.bridge->isLoaded()) return Value(std::move(list));
        const int32_t yr = ctx_.bridge->currentYear();
        const int32_t window = resolveArg(args, kwargs, 0, "window", Value(30)).asInt();
        for (const auto& ev : ctx_.bridge->chronicle().events()) {
            if (ev.isActiveNear(yr, window)) {
                std::map<std::string, Value> d;
                d["id"] = Value(ev.id);
                d["title"] = Value(ev.title);
                d["year"] = Value(static_cast<int>(ev.year));
                d["region"] = Value(ev.region);
                d["lat"] = Value(ev.location.latDeg);
                d["lon"] = Value(ev.location.lonDeg);
                d["scripture_ref"] = Value(ev.scriptureRef);
                d["summary"] = Value(ev.summary);
                list.push_back(Value(std::move(d)));
            }
        }
        return Value(std::move(list));
    });

    eval_.registerMemberFunction("chronicle", "show", [this](const auto& args, const auto& kwargs) -> Value {
        const bool empires = resolveArg(args, kwargs, 0, "empires", Value(true)).asBoolean(true);
        const bool routes = resolveArg(args, kwargs, 1, "routes", Value(true)).asBoolean(true);
        if (ctx_.onSetVisibility) ctx_.onSetVisibility(empires, routes);
        return Value();
    });

    // =========================================================================
    // 2. story.* — Cursor-based Timeline builder
    // =========================================================================
    eval_.registerMemberFunction("story", "title", [this](const auto& args, const auto& kwargs) -> Value {
        if (ctx_.timeline) ctx_.timeline->title = resolveArg(args, kwargs, 0, "text").asString();
        return Value();
    });

    eval_.registerMemberFunction("story", "source_line", [this](const auto& args, const auto& kwargs) -> Value {
        if (ctx_.timeline) ctx_.timeline->sourceLine = resolveArg(args, kwargs, 0, "text").asString();
        return Value();
    });

    eval_.registerMemberFunction("story", "show_year_badge", [this](const auto& args, const auto& kwargs) -> Value {
        if (ctx_.timeline) ctx_.timeline->showYearBadge = resolveArg(args, kwargs, 0, "show", Value(true)).asBoolean(true);
        return Value();
    });

    eval_.registerMemberFunction("story", "time", [this](const auto&, const auto&) -> Value {
        return Value(cursorSec_);
    });

    eval_.registerMemberFunction("story", "seek", [this](const auto& args, const auto& kwargs) -> Value {
        cursorSec_ = std::max(0.0, resolveArg(args, kwargs, 0, "t", Value(0.0)).asNumber());
        return Value(cursorSec_);
    });

    eval_.registerMemberFunction("story", "wait", [this](const auto& args, const auto& kwargs) -> Value {
        const double sec = std::max(0.0, resolveArg(args, kwargs, 0, "sec", Value(1.0)).asNumber());
        if (ctx_.timeline && hasLastCam_ && sec > 0.0) {
            ctx_.timeline->cameraTrack.push_back({cursorSec_ + sec, lastCam_});
        }
        cursorSec_ += sec;
        return Value(cursorSec_);
    });

    eval_.registerMemberFunction("story", "set_year", [this](const auto& args, const auto& kwargs) -> Value {
        const int32_t yr = static_cast<int32_t>(resolveArg(args, kwargs, 0, "year", Value(-960)).asInt());
        const double dur = std::max(0.0, resolveArg(args, kwargs, 1, "duration", Value(0.0)).asNumber());
        if (ctx_.timeline) {
            if (dur > 0.001) {
                ctx_.timeline->yearTrack.push_back({cursorSec_, lastYear_});
                ctx_.timeline->yearTrack.push_back({cursorSec_ + dur, yr});
            } else {
                ctx_.timeline->yearTrack.push_back({cursorSec_, yr});
            }
            hasStoryContent_ = true;
        }
        lastYear_ = yr;
        return Value(static_cast<int>(yr));
    });

    eval_.registerMemberFunction("story", "fly_to", [this](const auto& args, const auto& kwargs) -> Value {
        const double lat = resolveArg(args, kwargs, 0, "lat", Value(31.78)).asNumber();
        const double lon = resolveArg(args, kwargs, 1, "lon", Value(35.23)).asNumber();
        const double altM = std::max(1500.0, resolveArg(args, kwargs, 2, "alt_m", Value(250000.0)).asNumber());
        const double pitch = resolveArg(args, kwargs, 3, "pitch", Value(50.0)).asNumber();
        const double yaw = resolveArg(args, kwargs, 4, "yaw", Value(0.0)).asNumber();
        const double dur = std::max(0.0, resolveArg(args, kwargs, 5, "duration", Value(2.5)).asNumber());
        const double fov = resolveArg(args, kwargs, 6, "fov", Value(42.0)).asNumber();
        const Value gbVal = resolveArg(args, kwargs, 7, "globe_blend", Value());
        const bool advance = resolveArg(args, kwargs, 8, "advance", Value(true)).asBoolean(true);

        CameraState target;
        target.lat = lat;
        target.lon = lon;
        target.altitudeM = altM;
        target.pitchDeg = pitch;
        target.yawDeg = yaw;
        target.fovDeg = fov;
        target.globeBlend = gbVal.isNil() ? computeAutoGlobeBlend(altM)
                                          : std::clamp(gbVal.asNumber(), 0.0, 1.0);

        if (ctx_.timeline) {
            if (!hasLastCam_ || dur <= 0.001) {
                ctx_.timeline->cameraTrack.push_back({cursorSec_, target});
            } else {
                ctx_.timeline->cameraTrack.push_back({cursorSec_, lastCam_});
                ctx_.timeline->cameraTrack.push_back({cursorSec_ + dur, target});
            }
            hasStoryContent_ = true;
        }
        lastCam_ = target;
        hasLastCam_ = true;
        if (advance) cursorSec_ += dur;
        return Value(cursorSec_);
    });

    eval_.registerMemberFunction("story", "orbit", [this](const auto& args, const auto& kwargs) -> Value {
        const double lat = resolveArg(args, kwargs, 0, "lat", Value(lastCam_.lat)).asNumber();
        const double lon = resolveArg(args, kwargs, 1, "lon", Value(lastCam_.lon)).asNumber();
        const double altM = std::max(1500.0, resolveArg(args, kwargs, 2, "alt_m", Value(lastCam_.altitudeM)).asNumber());
        const double yawDelta = resolveArg(args, kwargs, 3, "yaw_delta", Value(35.0)).asNumber();
        const double pitch = resolveArg(args, kwargs, 4, "pitch", Value(46.0)).asNumber();
        const double dur = std::max(0.2, resolveArg(args, kwargs, 5, "duration", Value(4.0)).asNumber());
        const int steps = std::clamp(resolveArg(args, kwargs, 6, "steps", Value(6)).asInt(), 2, 24);
        const bool advance = resolveArg(args, kwargs, 7, "advance", Value(true)).asBoolean(true);

        const double startYaw = hasLastCam_ ? lastCam_.yawDeg : 0.0;
        const double gb = computeAutoGlobeBlend(altM);

        if (ctx_.timeline) {
            for (int i = 0; i <= steps; ++i) {
                const double u = static_cast<double>(i) / static_cast<double>(steps);
                CameraState cam;
                cam.lat = lat;
                cam.lon = lon;
                cam.altitudeM = altM;
                cam.pitchDeg = pitch;
                cam.yawDeg = startYaw + yawDelta * u;
                cam.fovDeg = 42.0;
                cam.globeBlend = gb;
                ctx_.timeline->cameraTrack.push_back({cursorSec_ + dur * u, cam});
                lastCam_ = cam;
            }
            hasLastCam_ = true;
            hasStoryContent_ = true;
        }
        if (advance) cursorSec_ += dur;
        return Value(cursorSec_);
    });

    eval_.registerMemberFunction("story", "travel", [this](const auto& args, const auto& kwargs) -> Value {
        const std::vector<GeoPoint> pts = parseGeoPoints(resolveArg(args, kwargs, 0, "points"));
        if (pts.size() < 2) return Value(cursorSec_);

        const double dur = std::max(0.2, resolveArg(args, kwargs, 1, "duration", Value(4.0)).asNumber());
        const bool followCam = resolveArg(args, kwargs, 2, "follow_camera", Value(true)).asBoolean(true);
        const double altM = std::max(5000.0, resolveArg(args, kwargs, 3, "alt_m", Value(180000.0)).asNumber());
        const double pitch = resolveArg(args, kwargs, 4, "pitch", Value(48.0)).asNumber();
        const double yaw = resolveArg(args, kwargs, 5, "yaw", Value(hasLastCam_ ? lastCam_.yawDeg : 0.0)).asNumber();
        const std::string colorHex = resolveArg(args, kwargs, 6, "color", Value("#FFA63D")).asString();
        const float widthKm = resolveArg(args, kwargs, 7, "width_km", Value(0.65)).asFloat();
        const bool dashed = resolveArg(args, kwargs, 8, "dashed", Value(false)).asBoolean(false);
        const float pulseSpeed = resolveArg(args, kwargs, 9, "pulse_speed", Value(0.35)).asFloat();
        const std::string headLabel = resolveArg(args, kwargs, 10, "head_label", Value("")).asString();
        const bool showHead = resolveArg(args, kwargs, 11, "show_head", Value(true)).asBoolean(true);
        const bool advance = resolveArg(args, kwargs, 12, "advance", Value(true)).asBoolean(true);

        if (ctx_.timeline) {
            MapRoute r;
            r.id = "story_route_" + std::to_string(++autoRouteCounter_);
            r.points = pts;
            r.revealStartSec = cursorSec_;
            r.revealEndSec = cursorSec_ + dur;
            r.widthKm = widthKm;
            r.color = parseHexColor(colorHex, r.color);
            r.coreColor = brightenColor(r.color);
            r.dashed = dashed;
            r.casing = true;
            r.pulseSpeed = pulseSpeed;
            r.showHeadMarker = showHead;
            r.headLabel = headLabel;
            ctx_.timeline->routes.push_back(std::move(r));

            if (followCam) {
                const int samples = std::clamp(static_cast<int>(pts.size() * 2 + 2), 4, 16);
                const double gb = computeAutoGlobeBlend(altM);
                for (int i = 0; i <= samples; ++i) {
                    const double u = static_cast<double>(i) / static_cast<double>(samples);
                    const GeoPoint p = Timeline::samplePolyline(pts, u);
                    CameraState cam;
                    cam.lat = p.lat;
                    cam.lon = p.lon;
                    cam.altitudeM = altM;
                    cam.pitchDeg = pitch;
                    cam.yawDeg = yaw;
                    cam.fovDeg = 42.0;
                    cam.globeBlend = gb;
                    ctx_.timeline->cameraTrack.push_back({cursorSec_ + dur * u, cam});
                    lastCam_ = cam;
                }
                hasLastCam_ = true;
            }
            hasStoryContent_ = true;
        }

        if (advance) cursorSec_ += dur;
        return Value(cursorSec_);
    });

    eval_.registerMemberFunction("story", "pin", [this](const auto& args, const auto& kwargs) -> Value {
        const std::string text = resolveArg(args, kwargs, 0, "text").asString();
        const double lat = resolveArg(args, kwargs, 1, "lat", Value(0.0)).asNumber();
        const double lon = resolveArg(args, kwargs, 2, "lon", Value(0.0)).asNumber();
        const std::string subtext = resolveArg(args, kwargs, 3, "subtext", Value("")).asString();
        const std::string kind = resolveArg(args, kwargs, 4, "kind", Value("site")).asString();
        const bool isPin = resolveArg(args, kwargs, 5, "pin", Value(true)).asBoolean(true);
        const double minAlt = resolveArg(args, kwargs, 6, "min_alt", Value(0.0)).asNumber();
        const double maxAlt = resolveArg(args, kwargs, 7, "max_alt", Value(3500000.0)).asNumber();
        const double elevOffset = resolveArg(args, kwargs, 8, "elev_offset_m", Value(120.0)).asNumber();

        if (ctx_.timeline && !text.empty()) {
            MapLabel l;
            l.text = text;
            l.subtext = subtext;
            l.lat = lat;
            l.lon = lon;
            l.elevOffsetM = elevOffset;
            l.kind = kind;
            l.minAltM = minAlt;
            l.maxAltM = maxAlt;
            l.appearSec = cursorSec_;
            l.pin = isPin;
            ctx_.timeline->labels.push_back(std::move(l));
            hasStoryContent_ = true;
        }
        return Value();
    });

    eval_.registerMemberFunction("story", "card", [this](const auto& args, const auto& kwargs) -> Value {
        const std::string title = resolveArg(args, kwargs, 0, "title").asString();
        const std::string subtitle = resolveArg(args, kwargs, 1, "subtitle", Value("")).asString();
        const std::string body = resolveArg(args, kwargs, 2, "body", Value("")).asString();
        const std::string badge = resolveArg(args, kwargs, 3, "badge", Value("")).asString();
        const std::string footer = resolveArg(args, kwargs, 4, "footer", Value("")).asString();
        const double dur = std::max(0.5, resolveArg(args, kwargs, 5, "duration", Value(4.5)).asNumber());
        const bool advance = resolveArg(args, kwargs, 6, "advance", Value(false)).asBoolean(false);

        if (ctx_.timeline && !title.empty()) {
            TimelineCard c;
            c.startSec = cursorSec_;
            c.endSec = cursorSec_ + dur;
            c.title = title;
            c.subtitle = subtitle;
            c.badge = badge;
            c.body = body;
            c.footer = footer;
            ctx_.timeline->cards.push_back(std::move(c));
            hasStoryContent_ = true;
        }
        if (advance) cursorSec_ += dur;
        return Value(cursorSec_);
    });

    eval_.registerMemberFunction("story", "subtitle", [this](const auto& args, const auto& kwargs) -> Value {
        const std::string text = resolveArg(args, kwargs, 0, "text").asString();
        const std::string chapter = resolveArg(args, kwargs, 1, "chapter", Value("")).asString();
        const double dur = std::max(0.5, resolveArg(args, kwargs, 2, "duration", Value(4.0)).asNumber());
        const double pad = std::max(0.0, resolveArg(args, kwargs, 3, "pad", Value(0.4)).asNumber());
        const bool advance = resolveArg(args, kwargs, 4, "advance", Value(false)).asBoolean(false);

        if (ctx_.timeline && !text.empty()) {
            TimelineBeat b;
            b.id = "beat_" + std::to_string(ctx_.timeline->beats.size() + 1);
            b.chapter = chapter;
            b.subtitleText = text;
            b.narrationText = text;
            b.startSec = cursorSec_;
            b.speechSec = dur;
            b.padSec = pad;
            ctx_.timeline->beats.push_back(std::move(b));
            hasStoryContent_ = true;
        }
        if (advance) cursorSec_ += dur + pad;
        return Value(cursorSec_);
    });

    eval_.registerMemberFunction("story", "cross_section", [this](const auto& args, const auto& kwargs) -> Value {
        const double lat0 = resolveArg(args, kwargs, 0, "lat0", Value(0.0)).asNumber();
        const double lon0 = resolveArg(args, kwargs, 1, "lon0", Value(0.0)).asNumber();
        const double lat1 = resolveArg(args, kwargs, 2, "lat1", Value(0.0)).asNumber();
        const double lon1 = resolveArg(args, kwargs, 3, "lon1", Value(0.0)).asNumber();
        const float floorM = resolveArg(args, kwargs, 4, "floor_m", Value(-450.0)).asFloat();
        const float waterM = resolveArg(args, kwargs, 5, "water_m", Value(0.0)).asFloat();
        const double dur = std::max(0.5, resolveArg(args, kwargs, 6, "duration", Value(5.0)).asNumber());
        const bool advance = resolveArg(args, kwargs, 7, "advance", Value(false)).asBoolean(false);

        if (ctx_.timeline) {
            ctx_.timeline->crossSection.enabled = true;
            ctx_.timeline->crossSection.startSec = cursorSec_;
            ctx_.timeline->crossSection.endSec = cursorSec_ + dur;
            ctx_.timeline->crossSection.p0 = {lat0, lon0};
            ctx_.timeline->crossSection.p1 = {lat1, lon1};
            ctx_.timeline->crossSection.floorM = floorM;
            ctx_.timeline->crossSection.waterLevelM = waterM;
            hasStoryContent_ = true;
        }
        if (advance) cursorSec_ += dur;
        return Value(cursorSec_);
    });

    eval_.registerMemberFunction("story", "pause", [this](const auto& args, const auto& kwargs) -> Value {
        const std::string prompt = resolveArg(args, kwargs, 0, "prompt",
                                              Value("Press Space to continue")).asString();
        if (ctx_.timeline) {
            ctx_.timeline->pausePoints.push_back({cursorSec_, prompt});
            hasStoryContent_ = true;
        }
        return Value(cursorSec_);
    });

    // =========================================================================
    // 3. route.* — Explicit non-cursor route additions
    // =========================================================================
    eval_.registerMemberFunction("route", "add", [this](const auto& args, const auto& kwargs) -> Value {
        const std::string id = resolveArg(args, kwargs, 0, "id",
                                          Value("route_" + std::to_string(++autoRouteCounter_))).asString();
        const std::vector<GeoPoint> pts = parseGeoPoints(resolveArg(args, kwargs, 1, "points"));
        if (!ctx_.timeline || pts.size() < 2) return Value(false);

        MapRoute r;
        r.id = id;
        r.points = pts;
        r.revealStartSec = resolveArg(args, kwargs, 2, "start_sec", Value(cursorSec_)).asNumber();
        r.revealEndSec = resolveArg(args, kwargs, 3, "end_sec", Value(r.revealStartSec + 4.0)).asNumber();
        r.widthKm = resolveArg(args, kwargs, 4, "width_km", Value(0.55)).asFloat();
        r.color = parseHexColor(resolveArg(args, kwargs, 5, "color", Value("#FFA63D")).asString(), r.color);
        r.coreColor = brightenColor(r.color);
        r.dashed = resolveArg(args, kwargs, 6, "dashed", Value(false)).asBoolean(false);
        r.pulseSpeed = resolveArg(args, kwargs, 7, "pulse_speed", Value(0.35)).asFloat();
        r.showHeadMarker = resolveArg(args, kwargs, 8, "show_head", Value(false)).asBoolean(false);
        r.headLabel = resolveArg(args, kwargs, 9, "head_label", Value("")).asString();
        ctx_.timeline->routes.push_back(std::move(r));
        hasStoryContent_ = true;
        return Value(true);
    });

    // =========================================================================
    // 4. cam.* — Direct live MapController control
    // =========================================================================
    eval_.registerMemberFunction("cam", "get", [this](const auto&, const auto&) -> Value {
        const CameraState c = ctx_.controller ? ctx_.controller->camera() : lastCam_;
        std::map<std::string, Value> d;
        d["lat"] = Value(c.lat);
        d["lon"] = Value(c.lon);
        d["alt_m"] = Value(c.altitudeM);
        d["pitch"] = Value(c.pitchDeg);
        d["yaw"] = Value(c.yawDeg);
        d["fov"] = Value(c.fovDeg);
        d["globe_blend"] = Value(c.globeBlend);
        return Value(std::move(d));
    });

    eval_.registerMemberFunction("cam", "fly_to", [this](const auto& args, const auto& kwargs) -> Value {
        if (!ctx_.controller) return Value(false);
        const double lat = resolveArg(args, kwargs, 0, "lat", Value(31.78)).asNumber();
        const double lon = resolveArg(args, kwargs, 1, "lon", Value(35.23)).asNumber();
        const double altM = std::max(1500.0, resolveArg(args, kwargs, 2, "alt_m", Value(250000.0)).asNumber());
        const double pitch = resolveArg(args, kwargs, 3, "pitch", Value(50.0)).asNumber();
        const double yaw = resolveArg(args, kwargs, 4, "yaw", Value(0.0)).asNumber();
        const double dur = std::max(0.05, resolveArg(args, kwargs, 5, "duration", Value(1.4)).asNumber());
        ctx_.controller->flyTo(lat, lon, altM, pitch, yaw, dur);
        return Value(true);
    });

    eval_.registerMemberFunction("cam", "set", [this](const auto& args, const auto& kwargs) -> Value {
        if (!ctx_.controller) return Value(false);
        CameraState c = ctx_.controller->camera();
        c.lat = resolveArg(args, kwargs, 0, "lat", Value(c.lat)).asNumber();
        c.lon = resolveArg(args, kwargs, 1, "lon", Value(c.lon)).asNumber();
        c.altitudeM = std::max(1500.0, resolveArg(args, kwargs, 2, "alt_m", Value(c.altitudeM)).asNumber());
        c.pitchDeg = resolveArg(args, kwargs, 3, "pitch", Value(c.pitchDeg)).asNumber();
        c.yawDeg = resolveArg(args, kwargs, 4, "yaw", Value(c.yawDeg)).asNumber();
        c.globeBlend = computeAutoGlobeBlend(c.altitudeM);
        ctx_.controller->setImmediate(c);
        return Value(true);
    });

    // =========================================================================
    // 5. ui.* — Interactive HUD toast & Chronicle Card
    // =========================================================================
    eval_.registerMemberFunction("ui", "toast", [this](const auto& args, const auto& kwargs) -> Value {
        const std::string text = resolveArg(args, kwargs, 0, "text").asString();
        const double sec = resolveArg(args, kwargs, 1, "sec", Value(2.6)).asNumber();
        if (ctx_.onToast) ctx_.onToast(text, sec);
        return Value();
    });

    eval_.registerMemberFunction("ui", "show_card", [this](const auto& args, const auto& kwargs) -> Value {
        if (!ctx_.liveCard) return Value(false);
        ctx_.liveCard->visible = true;
        ctx_.liveCard->title = resolveArg(args, kwargs, 0, "title").asString();
        ctx_.liveCard->subtitle = resolveArg(args, kwargs, 1, "subtitle", Value("")).asString();
        ctx_.liveCard->body = resolveArg(args, kwargs, 2, "body", Value("")).asString();
        ctx_.liveCard->badge = resolveArg(args, kwargs, 3, "badge", Value("")).asString();
        ctx_.liveCard->footer = resolveArg(args, kwargs, 4, "footer", Value("")).asString();
        return Value(true);
    });

    eval_.registerMemberFunction("ui", "hide_card", [this](const auto&, const auto&) -> Value {
        if (ctx_.liveCard) ctx_.liveCard->visible = false;
        return Value();
    });
}

bool ScriptEngine::runSource(const std::string& source, std::string* outError) {
    resetStoryBuilder();
    registerApi();

    eval_.evaluateSource(source);
    if (!eval_.getLastError().empty()) {
        if (outError) *outError = eval_.getLastError();
        std::cerr << "[Eatscript] Runtime error: " << eval_.getLastError() << "\n";
        loaded_ = false;
        return false;
    }

    finalizeTimeline();
    loaded_ = true;

    for (const auto& line : eval_.getLogs()) {
        std::cout << "[Eatscript] " << line << "\n";
    }
    return true;
}

bool ScriptEngine::runFile(const std::string& path, std::string* outError) {
    const std::string resolved = resolvePath(path);
    std::ifstream ifs(resolved);
    if (!ifs.is_open()) {
        const std::string msg = "Could not open Eatscript file: " + resolved;
        if (outError) *outError = msg;
        std::cerr << "[Eatscript] " << msg << "\n";
        return false;
    }
    std::ostringstream oss;
    oss << ifs.rdbuf();
    loadedPath_ = resolved;
    return runSource(oss.str(), outError);
}

bool ScriptEngine::reload(std::string* outError) {
    if (loadedPath_.empty()) {
        if (outError) *outError = "No script file loaded to reload.";
        return false;
    }
    return runFile(loadedPath_, outError);
}

bool ScriptEngine::hasHook(const std::string& funcName) const {
    return loaded_ && eval_.hasFunction(funcName);
}

void ScriptEngine::dispatchYearChanged(int32_t year) {
    if (!hasHook("on_year_change")) return;
    eval_.callFunction("on_year_change", {Value(static_cast<int>(year))});
}

void ScriptEngine::dispatchPoiSelected(const std::string& poiId) {
    if (!hasHook("on_select_poi") || !ctx_.bridge) return;
    for (const auto& poi : ctx_.bridge->chronicle().pois()) {
        if (poi.id == poiId) {
            if (auto kf = poi.evaluateAt(ctx_.bridge->currentYear())) {
                eval_.callFunction("on_select_poi", {poiToDict(poi, *kf)});
                return;
            }
        }
    }
    eval_.callFunction("on_select_poi", {Value(poiId)});
}

void ScriptEngine::dispatchFrame(double timeSec, double dtSec) {
    if (!hasHook("on_frame")) return;
    eval_.callFunction("on_frame", {Value(timeSec), Value(dtSec)});
}

} // namespace increation
