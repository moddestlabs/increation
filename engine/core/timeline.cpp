#include "core/timeline.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>

namespace increation {

namespace {

// Monotone cubic (Fritsch-Carlson) interpolation on a sorted (t, y) series
double evalMonotoneCubic(const std::vector<double>& ts,
                         const std::vector<double>& ys,
                         double t) {
    const size_t n = ts.size();
    if (n == 0) return 0.0;
    if (n == 1 || t <= ts.front()) return ys.front();
    if (t >= ts.back()) return ys.back();

    size_t i = 0;
    while (i + 1 < n && ts[i + 1] < t) {
        ++i;
    }

    std::vector<double> d(n - 1, 0.0);
    for (size_t k = 0; k + 1 < n; ++k) {
        const double h = ts[k + 1] - ts[k];
        d[k] = (h > 1e-9) ? (ys[k + 1] - ys[k]) / h : 0.0;
    }

    std::vector<double> m(n, 0.0);
    m[0] = d[0];
    m[n - 1] = d[n - 2];
    for (size_t k = 1; k + 1 < n; ++k) {
        m[k] = (d[k - 1] * d[k] <= 0.0) ? 0.0 : 0.5 * (d[k - 1] + d[k]);
    }

    for (size_t k = 0; k + 1 < n; ++k) {
        if (std::abs(d[k]) < 1e-12) {
            m[k] = 0.0;
            m[k + 1] = 0.0;
        } else {
            const double a = m[k] / d[k];
            const double b = m[k + 1] / d[k];
            const double s = a * a + b * b;
            if (s > 9.0) {
                const double tau = 3.0 / std::sqrt(s);
                m[k] = tau * a * d[k];
                m[k + 1] = tau * b * d[k];
            }
        }
    }

    const double h = ts[i + 1] - ts[i];
    if (h <= 1e-9) return ys[i];
    const double u = (t - ts[i]) / h;
    const double u2 = u * u;
    const double u3 = u2 * u;

    const double h00 = 2.0 * u3 - 3.0 * u2 + 1.0;
    const double h10 = u3 - 2.0 * u2 + u;
    const double h01 = -2.0 * u3 + 3.0 * u2;
    const double h11 = u3 - u2;
    return h00 * ys[i] + h10 * h * m[i] + h01 * ys[i + 1] + h11 * h * m[i + 1];
}

CameraState parseCameraJson(const nlohmann::json& j, const CameraState& fallback) {
    CameraState c = fallback;
    if (j.contains("lat")) c.lat = j["lat"].get<double>();
    if (j.contains("lon")) c.lon = j["lon"].get<double>();
    if (j.contains("altitude_m")) c.altitudeM = std::max(50.0, j["altitude_m"].get<double>());
    if (j.contains("pitch_deg")) c.pitchDeg = j["pitch_deg"].get<double>();
    if (j.contains("yaw_deg")) c.yawDeg = j["yaw_deg"].get<double>();
    if (j.contains("fov_deg")) c.fovDeg = j["fov_deg"].get<double>();
    if (j.contains("globe_blend")) c.globeBlend = std::clamp(j["globe_blend"].get<double>(), 0.0, 1.0);
    return c;
}

std::array<float, 3> parseHexColor(const std::string& hex, const std::array<float, 3>& fallback) {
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

} // namespace

bool Timeline::loadFromJsonFile(const std::string& path) {
    std::ifstream ifs(path);
    if (!ifs.is_open()) {
        std::cerr << "[Increation] Could not open timeline: " << path << "\n";
        return false;
    }

    nlohmann::json root;
    try {
        ifs >> root;
    } catch (const std::exception& e) {
        std::cerr << "[Increation] Timeline JSON parse error: " << e.what() << "\n";
        return false;
    }

    slug = root.value("slug", "untitled");
    title = root.value("title", slug);
    style = root.value("style", "map-explainer");
    sourceLine = root.value(
        "source_line",
        "Elevation: AWS Terrain Tiles  |  Imagery: Sentinel-2 Cloudless 2016 (EOX, CC BY 4.0)  |  Relief x3  |  Routes schematic");
    chroniclePath = root.value("chronicle_path", "");
    showYearBadge = root.value("show_year_badge", true);
    defaultYear = root.value("default_year", -960);
    totalDurationSec = root.value("duration_sec", 0.0);

    beats.clear();
    cameraTrack.clear();
    yearTrack.clear();
    routes.clear();
    labels.clear();
    cards.clear();
    pausePoints.clear();
    crossSection = {};

    CameraState lastCam{};
    double maxEnd = 0.0;

    if (root.contains("beats") && root["beats"].is_array()) {
        for (const auto& jb : root["beats"]) {
            TimelineBeat b;
            b.id = jb.value("id", "");
            b.chapter = jb.value("chapter", "");
            b.narrationText = jb.value("narration", "");
            b.subtitleText = jb.value("subtitle", b.narrationText);
            b.audioPath = jb.value("audio_path", "");
            b.startSec = jb.value("start_sec", maxEnd);
            b.speechSec = jb.value("speech_sec", 0.0);
            b.padSec = jb.value("pad_sec", 0.6);
            if (jb.contains("camera") && jb["camera"].is_object()) {
                b.camera = parseCameraJson(jb["camera"], lastCam);
                b.hasCamera = true;
                lastCam = b.camera;
                cameraTrack.push_back({b.startSec, b.camera});
            }
            if (jb.contains("historical_year") && jb["historical_year"].is_number_integer()) {
                yearTrack.push_back({b.startSec, jb["historical_year"].get<int32_t>()});
            }
            maxEnd = std::max(maxEnd, b.startSec + b.speechSec + b.padSec);
            beats.push_back(std::move(b));
        }
    }

    if (root.contains("camera_track") && root["camera_track"].is_array()) {
        cameraTrack.clear();
        for (const auto& jk : root["camera_track"]) {
            CameraKeyframe kf;
            kf.timeSec = jk.value("time_sec", 0.0);
            kf.state = parseCameraJson(jk, lastCam);
            lastCam = kf.state;
            cameraTrack.push_back(kf);
        }
    }

    if (root.contains("routes") && root["routes"].is_array()) {
        for (const auto& jr : root["routes"]) {
            MapRoute r;
            r.id = jr.value("id", "");
            r.revealStartSec = jr.value("reveal_start_sec", 0.0);
            r.revealEndSec = jr.value("reveal_end_sec", 4.0);
            r.widthKm = jr.value("width_km", 0.45f);
            r.dashed = jr.value("dashed", false);
            r.casing = jr.value("casing", true);
            r.pulseSpeed = jr.value("pulse_speed", 0.35f);
            if (jr.contains("color") && jr["color"].is_string()) {
                r.color = parseHexColor(jr["color"].get<std::string>(), r.color);
            }
            if (jr.contains("core_color") && jr["core_color"].is_string()) {
                r.coreColor = parseHexColor(jr["core_color"].get<std::string>(), r.coreColor);
            }
            if (jr.contains("points") && jr["points"].is_array()) {
                for (const auto& jp : jr["points"]) {
                    if (jp.is_array() && jp.size() >= 2) {
                        r.points.push_back({jp[0].get<double>(), jp[1].get<double>()});
                    }
                }
            }
            if (r.points.size() >= 2) {
                routes.push_back(std::move(r));
            }
        }
    }

    if (root.contains("labels") && root["labels"].is_array()) {
        for (const auto& jl : root["labels"]) {
            MapLabel l;
            l.text = jl.value("text", "");
            l.subtext = jl.value("subtext", "");
            l.lat = jl.value("lat", 0.0);
            l.lon = jl.value("lon", 0.0);
            l.elevOffsetM = jl.value("elev_offset_m", 120.0);
            l.kind = jl.value("kind", "site");
            l.minAltM = jl.value("min_alt_m", 0.0);
            l.maxAltM = jl.value("max_alt_m", 2000000.0);
            l.appearSec = jl.value("appear_sec", 0.0);
            l.pin = jl.value("pin", false);
            if (!l.text.empty()) {
                labels.push_back(std::move(l));
            }
        }
    }

    if (root.contains("cross_section") && root["cross_section"].is_object()) {
        const auto& jc = root["cross_section"];
        if (jc.contains("p0") && jc.contains("p1") &&
            jc["p0"].is_array() && jc["p0"].size() >= 2 &&
            jc["p1"].is_array() && jc["p1"].size() >= 2) {
            crossSection.enabled = true;
            crossSection.startSec = jc.value("start_sec", 0.0);
            crossSection.endSec = jc.value("end_sec", 0.0);
            crossSection.p0 = {jc["p0"][0].get<double>(), jc["p0"][1].get<double>()};
            crossSection.p1 = {jc["p1"][0].get<double>(), jc["p1"][1].get<double>()};
            crossSection.floorM = jc.value("floor_m", -450.0f);
            crossSection.waterLevelM = jc.value("water_level_m", -209.0f);
        }
    }

    std::sort(cameraTrack.begin(), cameraTrack.end(),
              [](const CameraKeyframe& a, const CameraKeyframe& b) { return a.timeSec < b.timeSec; });

    if (root.contains("year_track") && root["year_track"].is_array()) {
        yearTrack.clear();
        for (const auto& jy : root["year_track"]) {
            YearKeyframe yk;
            yk.timeSec = jy.value("time_sec", 0.0);
            yk.year = jy.value("year", defaultYear);
            yearTrack.push_back(yk);
        }
    }
    std::sort(yearTrack.begin(), yearTrack.end(),
              [](const YearKeyframe& a, const YearKeyframe& b) { return a.timeSec < b.timeSec; });

    if (totalDurationSec <= 0.0) {
        totalDurationSec = std::max(1.0, maxEnd);
    }
    return true;
}

CameraState Timeline::evaluateCamera(double timeSec) const {
    if (cameraTrack.empty()) {
        return CameraState{};
    }

    const size_t n = cameraTrack.size();
    std::vector<double> ts(n), lats(n), lons(n), logAlts(n), pitches(n), yaws(n), fovs(n), globes(n);
    for (size_t i = 0; i < n; ++i) {
        ts[i] = cameraTrack[i].timeSec;
        lats[i] = cameraTrack[i].state.lat;
        lons[i] = cameraTrack[i].state.lon;
        logAlts[i] = std::log(std::max(50.0, cameraTrack[i].state.altitudeM));
        pitches[i] = cameraTrack[i].state.pitchDeg;
        yaws[i] = cameraTrack[i].state.yawDeg;
        fovs[i] = cameraTrack[i].state.fovDeg;
        globes[i] = cameraTrack[i].state.globeBlend;
    }

    CameraState out;
    out.lat = evalMonotoneCubic(ts, lats, timeSec);
    out.lon = evalMonotoneCubic(ts, lons, timeSec);
    out.altitudeM = std::exp(evalMonotoneCubic(ts, logAlts, timeSec));
    out.pitchDeg = evalMonotoneCubic(ts, pitches, timeSec);
    out.yawDeg = evalMonotoneCubic(ts, yaws, timeSec);
    out.fovDeg = evalMonotoneCubic(ts, fovs, timeSec);
    out.globeBlend = std::clamp(evalMonotoneCubic(ts, globes, timeSec), 0.0, 1.0);

    // Subtle continuous drift so the camera never feels dead on holds (STYLE.md §5)
    out.yawDeg += std::sin(timeSec * 0.18) * 0.35;
    return out;
}

int32_t Timeline::evaluateHistoricalYear(double timeSec) const {
    if (yearTrack.empty()) return defaultYear;
    if (yearTrack.size() == 1 || timeSec <= yearTrack.front().timeSec) return yearTrack.front().year;
    if (timeSec >= yearTrack.back().timeSec) return yearTrack.back().year;

    size_t i = 0;
    while (i + 1 < yearTrack.size() && yearTrack[i + 1].timeSec < timeSec) {
        ++i;
    }
    const double t0 = yearTrack[i].timeSec;
    const double t1 = yearTrack[i + 1].timeSec;
    const double u = (t1 > t0 + 1e-6) ? std::clamp((timeSec - t0) / (t1 - t0), 0.0, 1.0) : 1.0;
    // Smoothstep interpolation between historical years
    const double s = u * u * (3.0 - 2.0 * u);
    const double y = static_cast<double>(yearTrack[i].year) +
                     (static_cast<double>(yearTrack[i + 1].year) - static_cast<double>(yearTrack[i].year)) * s;
    return static_cast<int32_t>(std::lround(y));
}

const TimelineBeat* Timeline::activeBeat(double timeSec) const {
    for (const auto& b : beats) {
        const double endSec = b.startSec + b.speechSec + b.padSec;
        if (timeSec >= b.startSec && timeSec < endSec) {
            return &b;
        }
    }
    return nullptr;
}

const TimelineCard* Timeline::activeCard(double timeSec) const {
    const TimelineCard* active = nullptr;
    for (const auto& c : cards) {
        if (timeSec >= c.startSec && timeSec <= c.endSec) {
            active = &c;
        }
    }
    return active;
}

GeoPoint Timeline::samplePolyline(const std::vector<GeoPoint>& points, double u) {
    if (points.empty()) return GeoPoint{};
    if (points.size() == 1 || u <= 0.0) return points.front();
    if (u >= 1.0) return points.back();

    std::vector<double> cumDist(points.size(), 0.0);
    double total = 0.0;
    for (size_t i = 1; i < points.size(); ++i) {
        const double dLat = points[i].lat - points[i - 1].lat;
        const double midLatRad = 0.5 * (points[i].lat + points[i - 1].lat) * (3.14159265358979323846 / 180.0);
        const double dLon = (points[i].lon - points[i - 1].lon) * std::cos(midLatRad);
        total += std::hypot(dLat, dLon);
        cumDist[i] = total;
    }
    if (total <= 1e-12) return points.front();

    const double target = std::clamp(u, 0.0, 1.0) * total;
    size_t idx = 0;
    while (idx + 1 < points.size() && cumDist[idx + 1] < target) {
        ++idx;
    }
    if (idx + 1 >= points.size()) return points.back();
    const double segLen = cumDist[idx + 1] - cumDist[idx];
    const double frac = (segLen > 1e-12) ? std::clamp((target - cumDist[idx]) / segLen, 0.0, 1.0) : 0.0;
    return {
        points[idx].lat + (points[idx + 1].lat - points[idx].lat) * frac,
        points[idx].lon + (points[idx + 1].lon - points[idx].lon) * frac
    };
}

} // namespace increation
