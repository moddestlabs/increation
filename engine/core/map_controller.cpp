#include "core/map_controller.hpp"

#include <GLFW/glfw3.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace increation {

namespace {
constexpr double kPi = 3.14159265358979323846;

double wrapDeltaDeg(double delta) {
    while (delta > 180.0) delta -= 360.0;
    while (delta < -180.0) delta += 360.0;
    return delta;
}

double wrapLonDeg(double lon) {
    while (lon > 180.0) lon -= 360.0;
    while (lon < -180.0) lon += 360.0;
    return lon;
}
} // namespace

MapController::MapController() {
    resetToDefault();
}

void MapController::setImmediate(const CameraState& cam) {
    flyActive_ = false;
    current_ = cam;
    target_ = cam;
    clampTarget();
    current_ = target_;
    current_.globeBlend = computeAutoGlobeBlend(current_.altitudeM);
    target_.globeBlend = current_.globeBlend;
}

void MapController::resetToDefault() {
    CameraState def{};
    def.lat = 31.7767;       // Jerusalem
    def.lon = 35.2345;
    def.altitudeM = 650000.0; // Regional Levant / Eastern Mediterranean overview
    def.pitchDeg = 54.0;
    def.yawDeg = 0.0;
    def.fovDeg = 42.0;
    def.globeBlend = computeAutoGlobeBlend(def.altitudeM);
    setImmediate(def);
}

void MapController::flyTo(double lat, double lon, double altitudeM,
                          double pitchDeg, double yawDeg, double durationSec) {
    flyStart_ = current_;
    flyEnd_ = current_;
    flyEnd_.lat = std::clamp(lat, -78.0, 78.0);
    flyEnd_.lon = lon;
    flyEnd_.altitudeM = std::clamp(altitudeM, kMinAltitudeM, kMaxAltitudeM);
    flyEnd_.pitchDeg = std::clamp(pitchDeg, 18.0, 88.0);
    flyEnd_.yawDeg = yawDeg;
    flyEnd_.globeBlend = computeAutoGlobeBlend(flyEnd_.altitudeM);

    flyElapsed_ = 0.0;
    flyDuration_ = std::max(0.2, durationSec);
    flyActive_ = true;
    target_ = flyEnd_;
}

void MapController::onMouseButton(int button, int action, int mods, double x, double y) {
    lastMouseX_ = x;
    lastMouseY_ = y;

    if (action == GLFW_PRESS) {
        flyActive_ = false;
        const bool shiftHeld = (mods & GLFW_MOD_SHIFT) != 0;
        if (button == GLFW_MOUSE_BUTTON_RIGHT || button == GLFW_MOUSE_BUTTON_MIDDLE ||
            (button == GLFW_MOUSE_BUTTON_LEFT && shiftHeld)) {
            rightDragging_ = true;
        } else if (button == GLFW_MOUSE_BUTTON_LEFT) {
            leftDragging_ = true;
        }
    } else if (action == GLFW_RELEASE) {
        if (button == GLFW_MOUSE_BUTTON_LEFT) {
            leftDragging_ = false;
            if ((mods & GLFW_MOD_SHIFT) != 0) rightDragging_ = false;
        }
        if (button == GLFW_MOUSE_BUTTON_RIGHT || button == GLFW_MOUSE_BUTTON_MIDDLE) {
            rightDragging_ = false;
        }
    }
}

void MapController::onCursorPos(double x, double y, uint32_t viewportW, uint32_t viewportH) {
    const double dx = x - lastMouseX_;
    const double dy = y - lastMouseY_;
    lastMouseX_ = x;
    lastMouseY_ = y;

    if (viewportW == 0 || viewportH == 0) return;

    if (leftDragging_) {
        panByPixels(dx, dy, viewportW, viewportH);
    } else if (rightDragging_) {
        orbitByDegrees(dx * 0.25, dy * 0.22);
    }
}

void MapController::panByPixels(double dx, double dy, uint32_t viewportW, uint32_t viewportH) {
    if (viewportW == 0 || viewportH == 0) return;
    flyActive_ = false;
    // Scale pan speed proportionally to camera altitude so the ground tracks the pointer naturally
    const double groundSpanM = target_.altitudeM * 2.0 * std::tan(target_.fovDeg * 0.5 * kPi / 180.0);
    const double metersPerPx = groundSpanM / static_cast<double>(viewportH);

    const double yawRad = target_.yawDeg * (kPi / 180.0);
    const double cosY = std::cos(yawRad);
    const double sinY = std::sin(yawRad);

    // Screen right = +dx, screen down = +dy; dragging right moves camera west (-lon)
    const double eastM = -(dx * cosY + dy * sinY) * metersPerPx;
    const double northM = (dy * cosY - dx * sinY) * metersPerPx;

    const double metersPerDegLat = 111320.0;
    const double cosLat = std::max(0.15, std::cos(target_.lat * kPi / 180.0));
    target_.lat += northM / metersPerDegLat;
    target_.lon += eastM / (metersPerDegLat * cosLat);
    clampTarget();
}

void MapController::zoomByScale(double scaleFactor) {
    if (scaleFactor <= 0.01 || !std::isfinite(scaleFactor)) return;
    flyActive_ = false;
    target_.altitudeM = std::clamp(target_.altitudeM / scaleFactor, kMinAltitudeM, kMaxAltitudeM);
    clampTarget();
}

void MapController::orbitByDegrees(double dYawDeg, double dPitchDeg) {
    flyActive_ = false;
    target_.yawDeg += dYawDeg;
    target_.pitchDeg = std::clamp(target_.pitchDeg + dPitchDeg, 18.0, 88.0);
    clampTarget();
}

void MapController::onScroll(double yoffset) {
    if (std::abs(yoffset) < 1e-6) return;
    flyActive_ = false;
    // Log-space zoom step: ~18% per notch
    const double factor = std::pow(0.84, yoffset);
    target_.altitudeM = std::clamp(target_.altitudeM * factor, kMinAltitudeM, kMaxAltitudeM);
    clampTarget();
}

void MapController::update(double dtSec,
                           bool moveNorth, bool moveSouth, bool moveWest, bool moveEast,
                           bool yawLeft, bool yawRight, bool zoomIn, bool zoomOut) {
    const double dt = std::clamp(dtSec, 0.0001, 0.1);

    if (moveNorth || moveSouth || moveWest || moveEast || yawLeft || yawRight || zoomIn || zoomOut) {
        flyActive_ = false;
        const double speedM = target_.altitudeM * 0.75 * dt;
        const double yawRad = target_.yawDeg * (kPi / 180.0);
        double fwd = (moveNorth ? 1.0 : 0.0) - (moveSouth ? 1.0 : 0.0);
        double right = (moveEast ? 1.0 : 0.0) - (moveWest ? 1.0 : 0.0);

        const double eastM = (right * std::cos(yawRad) + fwd * std::sin(yawRad)) * speedM;
        const double northM = (fwd * std::cos(yawRad) - right * std::sin(yawRad)) * speedM;
        const double metersPerDegLat = 111320.0;
        const double cosLat = std::max(0.15, std::cos(target_.lat * kPi / 180.0));
        target_.lat += northM / metersPerDegLat;
        target_.lon += eastM / (metersPerDegLat * cosLat);

        if (yawLeft) target_.yawDeg -= 55.0 * dt;
        if (yawRight) target_.yawDeg += 55.0 * dt;
        if (zoomIn) target_.altitudeM *= std::pow(0.32, dt);
        if (zoomOut) target_.altitudeM *= std::pow(3.12, dt);
        clampTarget();
    }

    if (flyActive_) {
        flyElapsed_ += dt;
        const double u = std::clamp(flyElapsed_ / flyDuration_, 0.0, 1.0);
        const double s = u * u * (3.0 - 2.0 * u);

        current_.lat = flyStart_.lat + (flyEnd_.lat - flyStart_.lat) * s;
        current_.lon = wrapLonDeg(flyStart_.lon + wrapDeltaDeg(flyEnd_.lon - flyStart_.lon) * s);

        // Log-space altitude interpolation with gentle mid-flight arc for long jumps
        const double logA0 = std::log(std::max(kMinAltitudeM, flyStart_.altitudeM));
        const double logA1 = std::log(std::max(kMinAltitudeM, flyEnd_.altitudeM));
        const double distDeg = std::hypot(flyEnd_.lat - flyStart_.lat, wrapDeltaDeg(flyEnd_.lon - flyStart_.lon));
        const double arcBoost = std::min(1.1, distDeg * 0.045) * std::sin(u * kPi);
        current_.altitudeM = std::clamp(std::exp(logA0 + (logA1 - logA0) * s + arcBoost),
                                        kMinAltitudeM, kMaxAltitudeM);

        current_.pitchDeg = flyStart_.pitchDeg + (flyEnd_.pitchDeg - flyStart_.pitchDeg) * s;
        current_.yawDeg = flyStart_.yawDeg + (flyEnd_.yawDeg - flyStart_.yawDeg) * s;
        current_.fovDeg = flyStart_.fovDeg + (flyEnd_.fovDeg - flyStart_.fovDeg) * s;
        current_.globeBlend = computeAutoGlobeBlend(current_.altitudeM);

        if (u >= 1.0) {
            flyActive_ = false;
            target_ = current_;
        }
        return;
    }

    // Exponential damping toward target (shortest-angle longitude wrap avoids 360-deg dateline whip)
    const double alpha = 1.0 - std::exp(-12.0 * dt);
    current_.lat += (target_.lat - current_.lat) * alpha;
    current_.lon = wrapLonDeg(current_.lon + wrapDeltaDeg(target_.lon - current_.lon) * alpha);

    const double logCur = std::log(std::max(kMinAltitudeM, current_.altitudeM));
    const double logTgt = std::log(std::max(kMinAltitudeM, target_.altitudeM));
    current_.altitudeM = std::exp(logCur + (logTgt - logCur) * alpha);

    current_.pitchDeg += (target_.pitchDeg - current_.pitchDeg) * alpha;
    current_.yawDeg += (target_.yawDeg - current_.yawDeg) * alpha;
    current_.fovDeg += (target_.fovDeg - current_.fovDeg) * alpha;
    current_.globeBlend = computeAutoGlobeBlend(current_.altitudeM);
}

void MapController::clampTarget() {
    target_.lat = std::clamp(target_.lat, -78.0, 78.0);
    while (target_.lon > 180.0) target_.lon -= 360.0;
    while (target_.lon < -180.0) target_.lon += 360.0;
    target_.altitudeM = std::clamp(target_.altitudeM, kMinAltitudeM, kMaxAltitudeM);
    target_.pitchDeg = std::clamp(target_.pitchDeg, 18.0, 88.0);
    target_.globeBlend = computeAutoGlobeBlend(target_.altitudeM);
}

double MapController::computeAutoGlobeBlend(double altitudeM) {
    if (altitudeM <= kGlobeBlendStartM) return 0.0;
    if (altitudeM >= kGlobeBlendEndM) return 1.0;
    const double t = (std::log(altitudeM) - std::log(kGlobeBlendStartM)) /
                     (std::log(kGlobeBlendEndM) - std::log(kGlobeBlendStartM));
    return t * t * (3.0 - 2.0 * t);
}

std::string MapController::formatKeyframeJson(int32_t historicalYear, double timeSec) const {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(4);
    oss << "{\n"
        << "  \"time_sec\": " << std::setprecision(2) << timeSec << ",\n"
        << "  \"historical_year\": " << historicalYear << ",\n"
        << "  \"lat\": " << std::setprecision(4) << current_.lat << ",\n"
        << "  \"lon\": " << current_.lon << ",\n"
        << "  \"altitude_m\": " << std::setprecision(0) << current_.altitudeM << ",\n"
        << "  \"pitch_deg\": " << std::setprecision(1) << current_.pitchDeg << ",\n"
        << "  \"yaw_deg\": " << current_.yawDeg << ",\n"
        << "  \"globe_blend\": " << std::setprecision(2) << current_.globeBlend << "\n"
        << "}";
    return oss.str();
}

} // namespace increation
