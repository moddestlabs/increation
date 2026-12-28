#include "increation/geo_types.hpp"

#include <algorithm>
#include <cmath>

namespace increation {

Vec2f MapProjection::latLonToWorld(LatLon geo) const noexcept {
    const double lonSpan = std::max(1e-6, bounds.maxLonDeg - bounds.minLonDeg);
    const double latSpan = std::max(1e-6, bounds.maxLatDeg - bounds.minLatDeg);

    const double u = (geo.lonDeg - bounds.minLonDeg) / lonSpan; // 0 (West)  .. 1 (East)  -> +X is East
    const double v = (geo.latDeg - bounds.minLatDeg) / latSpan; // 0 (South) .. 1 (North) -> +Z is North

    const float x = static_cast<float>((u - 0.5) * static_cast<double>(worldWidth));
    const float z = static_cast<float>((v - 0.5) * static_cast<double>(worldHeight));
    return {bounds.wrapLongitude ? wrapWorldX(x) : x, z};
}

LatLon MapProjection::worldToLatLon(Vec2f worldXZ) const noexcept {
    const float x = bounds.wrapLongitude ? wrapWorldX(worldXZ.x) : worldXZ.x;
    const double u = (static_cast<double>(x) / static_cast<double>(worldWidth)) + 0.5;
    const double v = (static_cast<double>(worldXZ.y) / static_cast<double>(worldHeight)) + 0.5;

    const double lon = bounds.minLonDeg + u * (bounds.maxLonDeg - bounds.minLonDeg);
    const double lat = bounds.minLatDeg + v * (bounds.maxLatDeg - bounds.minLatDeg);
    return {
        std::clamp(lat, -90.0, 90.0),
        lon
    };
}

float MapProjection::wrapWorldX(float x) const noexcept {
    if (!bounds.wrapLongitude || worldWidth <= 0.0f) {
        return x;
    }
    const float halfW = worldWidth * 0.5f;
    float shifted = std::fmod(x + halfW, worldWidth);
    if (shifted < 0.0f) {
        shifted += worldWidth;
    }
    return shifted - halfW;
}

float MapProjection::wrappedDeltaX(float fromX, float toX) const noexcept {
    float dx = toX - fromX;
    if (bounds.wrapLongitude && worldWidth > 0.0f) {
        const float halfW = worldWidth * 0.5f;
        if (dx > halfW) {
            dx -= worldWidth;
        } else if (dx < -halfW) {
            dx += worldWidth;
        }
    }
    return dx;
}

MapProjection MapProjection::makeFullEarth(float widthMeters, float heightMeters) noexcept {
    MapProjection proj;
    proj.bounds = GeoBounds{-90.0, 90.0, -180.0, 180.0, true};
    proj.worldWidth = widthMeters;
    proj.worldHeight = heightMeters;
    return proj;
}

MapProjection MapProjection::makeMediterraneanSlice(float widthMeters, float heightMeters) noexcept {
    MapProjection proj;
    proj.bounds = GeoBounds{28.0, 48.0, -10.0, 38.0, false};
    proj.worldWidth = widthMeters;
    proj.worldHeight = heightMeters;
    return proj;
}

MapProjection MapProjection::makeAncientNearEastSlice(float widthMeters, float heightMeters) noexcept {
    MapProjection proj;
    proj.bounds = GeoBounds{20.0, 48.0, -10.0, 56.0, false};
    proj.worldWidth = widthMeters;
    proj.worldHeight = heightMeters;
    return proj;
}

} // namespace increation
