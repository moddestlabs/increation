#pragma once

#include "core/timeline.hpp"

#include <string>

namespace increation {

/**
 * Interactive true-scale geographic camera controller (Google Earth / Mapbox style).
 * Supports smooth ground-scaled panning, right-drag orbit/tilt, log-space altitude zoom
 * from valley floor (1.5 km) to full-Earth orbit (12,000 km) with automatic globe dissolve,
 * smooth fly-to transitions, and timeline.json keyframe capture.
 */
class MapController {
public:
    MapController();

    void setImmediate(const CameraState& cam);
    void resetToDefault();

    void flyTo(double lat, double lon, double altitudeM,
               double pitchDeg = 50.0, double yawDeg = 0.0,
               double durationSec = 1.4);

    // Input handlers (call from GLFW callbacks when UI does not capture pointer/keyboard)
    void onMouseButton(int button, int action, int mods, double x, double y);
    void onCursorPos(double x, double y, uint32_t viewportW, uint32_t viewportH);
    void onScroll(double yoffset);

    // Direct touch / gesture helpers (in viewport pixel deltas, scale > 1 zooms in)
    void panByPixels(double dx, double dy, uint32_t viewportW, uint32_t viewportH);
    void zoomByScale(double scaleFactor);
    void orbitByDegrees(double dYawDeg, double dPitchDeg);

    // Per-frame update (dtSec in seconds; pass GLFW key states for smooth WASD/QE pan/orbit)
    void update(double dtSec,
                bool moveNorth, bool moveSouth, bool moveWest, bool moveEast,
                bool yawLeft, bool yawRight, bool zoomIn, bool zoomOut);

    const CameraState& camera() const { return current_; }
    const CameraState& targetCamera() const { return target_; }
    bool isDragging() const { return leftDragging_ || rightDragging_; }
    bool isFlying() const { return flyActive_; }

    // Format current camera + historical year as a ready-to-paste timeline.json keyframe snippet
    std::string formatKeyframeJson(int32_t historicalYear, double timeSec = 0.0) const;

    // Altitude thresholds for automatic flat-map <-> globe dissolve
    static constexpr double kMinAltitudeM = 1500.0;
    static constexpr double kMaxAltitudeM = 12000000.0;
    static constexpr double kGlobeBlendStartM = 1400000.0;
    static constexpr double kGlobeBlendEndM = 3400000.0;

private:
    void clampTarget();
    static double computeAutoGlobeBlend(double altitudeM);

    CameraState current_{};
    CameraState target_{};

    // Drag state
    bool leftDragging_ = false;
    bool rightDragging_ = false;
    double lastMouseX_ = 0.0;
    double lastMouseY_ = 0.0;

    // Fly-to state
    bool flyActive_ = false;
    double flyElapsed_ = 0.0;
    double flyDuration_ = 1.4;
    CameraState flyStart_{};
    CameraState flyEnd_{};
};

} // namespace increation
