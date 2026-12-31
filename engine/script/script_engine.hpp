#pragma once

#include "core/map_controller.hpp"
#include "core/timeline.hpp"
#include "increation/chronicle_bridge.hpp"
#include "render/overlay_pass.hpp"

#include <eatsbits/eatscript/evaluator.hpp>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace increation {

struct ScriptHostContext {
    ChronicleBridge* bridge = nullptr;
    MapController* controller = nullptr;
    Timeline* timeline = nullptr;
    ChronicleCardHud* liveCard = nullptr;
    std::string repoRoot;

    std::function<void(const std::string&, double)> onToast;
    std::function<void(bool, bool)> onSetVisibility;
    std::function<void()> onChronicleDirty;
};

/**
 * Embedded Eatscript host for Increation.
 * Supports:
 *  - Story / Director mode: populates increation::Timeline via cursor-based story.* & route.* APIs
 *    (compatible with interactive guided tours, preview playback, and 4K/60fps VideoExporter).
 *  - Live Interactive mode: optional callbacks on_year_change(year), on_select_poi(poi), on_frame(t, dt)
 *    plus chronicle.*, cam.*, and ui.* control.
 */
class ScriptEngine {
public:
    ScriptEngine() = default;

    void bind(const ScriptHostContext& ctx);

    bool runFile(const std::string& path, std::string* outError = nullptr);
    bool runSource(const std::string& source, std::string* outError = nullptr);
    bool reload(std::string* outError = nullptr);

    [[nodiscard]] bool isLoaded() const { return loaded_; }
    [[nodiscard]] bool hasStoryTimeline() const { return hasStoryContent_; }
    [[nodiscard]] const std::string& loadedPath() const { return loadedPath_; }
    [[nodiscard]] const std::vector<std::string>& logs() const { return eval_.getLogs(); }

    // Live interactive hooks (no-op if script doesn't define the function)
    [[nodiscard]] bool hasHook(const std::string& funcName) const;
    void dispatchYearChanged(int32_t year);
    void dispatchPoiSelected(const std::string& poiId);
    void dispatchFrame(double timeSec, double dtSec);

private:
    void registerApi();
    void resetStoryBuilder();
    void finalizeTimeline();

    std::string resolvePath(const std::string& rawPath) const;
    static double computeAutoGlobeBlend(double altitudeM);
    static std::array<float, 3> parseHexColor(const std::string& hex,
                                              const std::array<float, 3>& fallback);
    static std::array<float, 3> brightenColor(const std::array<float, 3>& rgb);
    std::vector<GeoPoint> parseGeoPoints(const eatsbits::eatscript::Value& val) const;
    eatsbits::eatscript::Value poiToDict(const HistoricalPoi& poi, const PoiKeyframe& kf) const;

    ScriptHostContext ctx_{};
    eatsbits::eatscript::Evaluator eval_{};
    std::string loadedPath_;
    bool loaded_ = false;
    bool hasStoryContent_ = false;

    // Implicit story timeline builder cursor
    double cursorSec_ = 0.0;
    CameraState lastCam_{};
    bool hasLastCam_ = false;
    int32_t lastYear_ = -960;
    uint32_t autoRouteCounter_ = 0;
};

} // namespace increation
