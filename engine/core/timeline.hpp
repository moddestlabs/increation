#pragma once

#include <array>
#include <string>
#include <vector>

namespace increation {

struct CameraState {
    double lat = 32.82;          // Degrees North (Sea of Galilee default)
    double lon = 35.60;          // Degrees East
    double altitudeM = 45000.0;  // Meters (interpolated in log space)
    double pitchDeg = 52.0;      // 90 = straight down, 0 = horizon
    double yawDeg = 0.0;         // 0 = North up
    double fovDeg = 42.0;
    double globeBlend = 0.0;     // 0 = flat map, 1 = whole-Earth globe
};

struct CameraKeyframe {
    double timeSec = 0.0;
    CameraState state;
};

struct YearKeyframe {
    double timeSec = 0.0;
    int32_t year = -960;
};

struct GeoPoint {
    double lat = 0.0;
    double lon = 0.0;
};

struct MapRoute {
    std::string id;
    std::vector<GeoPoint> points;
    double revealStartSec = 0.0;
    double revealEndSec = 4.0;
    float widthKm = 0.45f;
    std::array<float, 3> color = {1.0f, 0.651f, 0.239f};       // #FFA63D data amber
    std::array<float, 3> coreColor = {1.0f, 0.765f, 0.420f};   // #FFC36B core
    bool dashed = false;
    bool casing = true;
    float pulseSpeed = 0.35f;
    bool showHeadMarker = false;
    std::string headLabel;
};

struct TimelineCard {
    double startSec = 0.0;
    double endSec = 0.0;
    std::string title;
    std::string subtitle;
    std::string badge;
    std::string body;
    std::string footer;
};

struct TimelinePausePoint {
    double timeSec = 0.0;
    std::string prompt;
};

struct MapLabel {
    std::string text;
    std::string subtext;         // Optional Greek/Hebrew or elevation subtitle
    double lat = 0.0;
    double lon = 0.0;
    double elevOffsetM = 120.0;
    std::string kind = "site";   // "region" | "sea" | "site" | "peak"
    double minAltM = 0.0;
    double maxAltM = 2000000.0;
    double appearSec = 0.0;
    bool pin = false;
};

struct TimelineBeat {
    std::string id;
    std::string chapter;
    std::string narrationText;
    std::string subtitleText;
    std::string audioPath;
    double startSec = 0.0;
    double speechSec = 0.0;
    double padSec = 0.6;
    CameraState camera;
    bool hasCamera = false;
};

struct CrossSectionDef {
    bool enabled = false;
    double startSec = 0.0;
    double endSec = 0.0;
    GeoPoint p0{};
    GeoPoint p1{};
    float floorM = -450.0f;
    float waterLevelM = -209.0f;
};

struct Timeline {
    std::string slug;
    std::string title;
    std::string style = "map-explainer";
    std::string sourceLine;
    std::string chroniclePath;
    bool showYearBadge = true;
    int32_t defaultYear = -960;
    double totalDurationSec = 10.0;
    std::vector<TimelineBeat> beats;
    std::vector<CameraKeyframe> cameraTrack;
    std::vector<YearKeyframe> yearTrack;
    std::vector<MapRoute> routes;
    std::vector<MapLabel> labels;
    std::vector<TimelineCard> cards;
    std::vector<TimelinePausePoint> pausePoints;
    CrossSectionDef crossSection;

    bool loadFromJsonFile(const std::string& path);
    CameraState evaluateCamera(double timeSec) const;
    int32_t evaluateHistoricalYear(double timeSec) const;
    const TimelineBeat* activeBeat(double timeSec) const;
    const TimelineCard* activeCard(double timeSec) const;

    static GeoPoint samplePolyline(const std::vector<GeoPoint>& points, double u);
};

} // namespace increation
