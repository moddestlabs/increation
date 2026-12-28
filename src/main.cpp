#include "increation/increation_session.hpp"
#include "increation/command_palette.hpp"
#include "encharted/audio_foley.hpp"
#include "encharted/chart_renderer.hpp"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cmath>
#include <filesystem>
#include <iostream>
#include <string>
#if defined(__EMSCRIPTEN__)
#include <emscripten/html5.h>
#endif

int main(int argc, char** argv) {
#if !defined(__EMSCRIPTEN__)
    // Ensure working directory resolves scenes/ and data/ even when launched from build/Release/
    {
        namespace fs = std::filesystem;
        auto hasProjectData = [](const fs::path& dir) {
            return fs::exists(dir / "data" / "biblical_world_chronicle.json") ||
                   fs::exists(dir / "data" / "mediterranean_chronicle.json");
        };
        if (!hasProjectData(fs::current_path())) {
            fs::path exeDir = (argc > 0 && argv[0]) ? fs::weakly_canonical(fs::path(argv[0])).parent_path() : fs::current_path();
            const fs::path candidates[] = {
                fs::current_path().parent_path(),
                fs::current_path().parent_path().parent_path(),
                exeDir,
                exeDir.parent_path(),
                exeDir.parent_path().parent_path()
            };
            for (const auto& c : candidates) {
                if (!c.empty() && hasProjectData(c)) {
                    fs::current_path(c);
                    break;
                }
            }
        }
    }
#endif

#if defined(__EMSCRIPTEN__)
    static std::string scriptPath = "scenes/biblical_world.eats";
#else
    std::string scriptPath = "scenes/biblical_world.eats";
#endif
    std::string outputPngPath;
    uint32_t width = 1280;
    uint32_t height = 720;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if ((arg == "--render-png" || arg == "--snapshot") && i + 1 < argc) {
            outputPngPath = argv[++i];
        } else if (arg == "--script" && i + 1 < argc) {
            scriptPath = argv[++i];
        } else if (arg == "--width" && i + 1 < argc) {
            width = static_cast<uint32_t>(std::stoul(argv[++i]));
        } else if (arg == "--height" && i + 1 < argc) {
            height = static_cast<uint32_t>(std::stoul(argv[++i]));
        }
    }

#if defined(__EMSCRIPTEN__)
    static encharted::ChartWorld world;
    static encharted::ChartScriptEngine scriptEngine(world);
    static increation::IncreationSession session;
#else
    encharted::ChartWorld world;
    encharted::ChartScriptEngine scriptEngine(world);
    increation::IncreationSession session;
#endif
    session.registerScriptBindings(scriptEngine, world);

    if (std::filesystem::exists(scriptPath)) {
        std::cout << "[Increation] Executing Eatscript historical recipe: " << scriptPath << "\n";
        if (!scriptEngine.executeFile(scriptPath)) {
            std::cerr << "[Increation] Eatscript error: " << scriptEngine.lastError() << "\n";
            session.configureRegion("Full Earth", increation::GeoBounds{-90.0, 90.0, -180.0, 180.0, true}, 8192.0f, 4096.0f, 3000u);
            session.bindToWorld(world);
            session.loadDem("data/earth_global.dem16", world);
            session.loadClimate("data/earth_global.clim", world);
            session.loadRivers("data/earth_global.rivers", world);
            session.loadChronicle("data/biblical_world_chronicle.json");
            session.setYear(-960, world, false);
            session.setHeroLatLon(increation::LatLon{31.7767, 35.2345}, world);
        }
    } else {
        std::cout << "[Increation] Script not found; booting default Full Earth Biblical & Ancient World (960 BCE)...\n";
        session.configureRegion("Full Earth", increation::GeoBounds{-90.0, 90.0, -180.0, 180.0, true}, 8192.0f, 4096.0f, 3000u);
        session.bindToWorld(world);
        session.loadDem("data/earth_global.dem16", world);
        session.loadClimate("data/earth_global.clim", world);
        session.loadRivers("data/earth_global.rivers", world);
        session.loadChronicle("data/biblical_world_chronicle.json");
        session.setYear(-960, world, true);
        session.setHeroLatLon(increation::LatLon{31.7767, 35.2345}, world);
    }

    encharted::ChartStats stats = world.rebuildWorldGeometry(world.hero().pos.x, world.hero().pos.z);
    std::cout << "[Increation] Living Cartography Earth initialized (" << increation::IncreationSession::formatYear(session.currentYear()) << "):\n"
              << "  - Active Historical POIs    : " << session.snapshot().activePois.size() << "\n"
              << "  - Active Routes & Journeys  : " << session.snapshot().activeRoutes.size() << "\n"
              << "  - Active Empires            : " << session.snapshot().activeEmpires.size() << "\n"
              << "  - Chronicle Events          : " << session.chronicle().eventCount() << "\n"
              << "  - Tabletop Relief Triangles : " << stats.mapSurfaceTriangles << "\n"
              << "  - Standee Entities          : " << stats.standeeCount << "\n"
              << "  - Time Scrubber Controls    : Drag Timeline / Era Tabs, -/+ (+/-10y), Shift -/+ (+/-1y), ,/. (+/-100y), 0 (960 BCE)\n"
              << "  - Historical Navigation     : Ctrl+K (Cities/Events/Journeys/Years), Click City or I (Chronicle Card), M (Relief/Parchment), T or Slider (Day/Night), 1-9/Tab\n";

#if !defined(__EMSCRIPTEN__)
    if (!outputPngPath.empty()) {
        return encharted::ChartRenderer::renderToPng(world, width, height, outputPngPath) ? 0 : 1;
    }
#endif

#if defined(__EMSCRIPTEN__)
    static encharted::AudioFoleyEngine foley;
    static increation::CommandPalette palette;
#else
    encharted::AudioFoleyEngine foley;
    increation::CommandPalette palette;
#endif
    foley.init(true);

    struct InputState {
        increation::IncreationSession* session{nullptr};
        increation::CommandPalette* palette{nullptr};
        encharted::ChartWorld* world{nullptr};
        GLFWwindow* window{nullptr};
        size_t currentCityIdx{0};
        bool pendingRebuild{false};
        bool callbackInstalled{false};
    };
    static InputState s_input{};
    s_input.session = &session;
    s_input.palette = &palette;
    s_input.world = &world;

#if defined(__EMSCRIPTEN__)
    enum class TouchMode { None, Stick, MapPan, PinchZoom, Timeline, DayNight };
    struct TouchState {
        TouchMode mode{TouchMode::None};
        long activeId{-1};
        float stickOriginCssX{0.0f}, stickOriginCssY{0.0f};
        float stickCurCssX{0.0f}, stickCurCssY{0.0f};
        float stickRadiusCss{58.0f};
        float panStartCssX{0.0f}, panStartCssY{0.0f};
        float panLastCssX{0.0f}, panLastCssY{0.0f};
        bool panMoved{false};
        float pinchLastMidX{0.0f}, pinchLastMidY{0.0f};
        float pinchLastDist{0.0f};
        float scaleX{1.0f}, scaleY{1.0f};
        double lastTouchEndTime{-10.0};
    };
    static TouchState s_touch{};

    static auto getCanvasMetrics = [](float& cssW, float& cssH, float& vpW, float& vpH, float& sx, float& sy) {
        double cw = 1.0, ch = 1.0;
        emscripten_get_element_css_size("#canvas", &cw, &ch);
        int fbW = 1, fbH = 1;
        if (s_input.window) {
            glfwGetFramebufferSize(s_input.window, &fbW, &fbH);
        }
        cssW = static_cast<float>(std::max(1.0, cw));
        cssH = static_cast<float>(std::max(1.0, ch));
        vpW  = static_cast<float>(std::max(1, fbW));
        vpH  = static_cast<float>(std::max(1, fbH));
        sx   = vpW / cssW;
        sy   = vpH / cssH;
        s_touch.scaleX = sx;
        s_touch.scaleY = sy;
    };

    static auto updateStickVector = [](float curCssX, float curCssY) {
        const float dx = curCssX - s_touch.stickOriginCssX;
        const float dy = curCssY - s_touch.stickOriginCssY;
        const float dist = std::hypot(dx, dy);
        const float maxR = s_touch.stickRadiusCss;
        const float dead = 6.0f;
        const float clampedDist = std::min(dist, maxR);
        if (dist > 0.001f) {
            s_touch.stickCurCssX = s_touch.stickOriginCssX + (dx / dist) * clampedDist;
            s_touch.stickCurCssY = s_touch.stickOriginCssY + (dy / dist) * clampedDist;
        } else {
            s_touch.stickCurCssX = s_touch.stickOriginCssX;
            s_touch.stickCurCssY = s_touch.stickOriginCssY;
        }
        if (dist <= dead) {
            encharted::ChartRenderer::setTouchMove(0.0f, 0.0f, false);
        } else {
            const float norm = std::clamp((dist - dead) / (maxR - dead), 0.0f, 1.0f);
            const float mx = (dx / dist) * norm;
            const float mz = -(dy / dist) * norm; // Screen up (-dy) = North (+Z)
            encharted::ChartRenderer::setTouchMove(mx, mz, norm > 0.90f);
        }
    };

    auto onTouchStart = [](int /*eventType*/, const EmscriptenTouchEvent* e, void* /*userData*/) -> EM_BOOL {
        if (!e || !s_input.session || !s_input.world || !s_input.palette || e->numTouches <= 0) return EM_FALSE;
        auto& sess = *s_input.session;
        auto& pal  = *s_input.palette;
        auto& w    = *s_input.world;

        float cssW, cssH, vpW, vpH, sx, sy;
        getCanvasMetrics(cssW, cssH, vpW, vpH, sx, sy);

        // 2+ fingers anywhere -> immediate multi-touch pan & pinch-to-zoom
        if (e->numTouches >= 2) {
            encharted::ChartRenderer::setTouchMove(0.0f, 0.0f, false);
            sess.setTimelineInteractionState(false, false);
            sess.setDayNightSliderInteractionState(false, false);
            const float x0 = static_cast<float>(e->touches[0].targetX);
            const float y0 = static_cast<float>(e->touches[0].targetY);
            const float x1 = static_cast<float>(e->touches[1].targetX);
            const float y1 = static_cast<float>(e->touches[1].targetY);
            s_touch.mode = TouchMode::PinchZoom;
            s_touch.pinchLastMidX = 0.5f * (x0 + x1);
            s_touch.pinchLastMidY = 0.5f * (y0 + y1);
            s_touch.pinchLastDist = std::hypot(x1 - x0, y1 - y0);
            return EM_TRUE;
        }

        // Single finger touch
        const auto& t = e->touches[0];
        const float cx = static_cast<float>(t.targetX);
        const float cy = static_cast<float>(t.targetY);
        const float fx = cx * sx;
        const float fy = cy * sy;

        if (pal.isOpen()) {
            pal.handleMouseMove(fx, fy, vpW, vpH);
            if (pal.handleMouseClick(fx, fy, vpW, vpH, sess, w)) {
                s_input.pendingRebuild = true;
            }
            s_touch.mode = TouchMode::None;
            return EM_TRUE;
        }

        if (sess.handleChronicleCardClick(fx, fy, vpW, vpH)) {
            s_touch.mode = TouchMode::None;
            return EM_TRUE;
        }

        if (increation::IncreationSession::isPointInDayNightSlider(fx, fy, vpW, vpH)) {
            s_touch.mode = TouchMode::DayNight;
            s_touch.activeId = t.identifier;
            sess.setDayNightSliderInteractionState(true, true);
            w.setUseDayNightCycle(false);
            w.setTimeOfDay(increation::IncreationSession::timeOfDayFromSliderX(fx, vpW, vpH));
            return EM_TRUE;
        }

        if (increation::IncreationSession::isPointInTimelineBar(fx, fy, vpW, vpH)) {
            const int tabIdx = sess.hitTestTimelineZoomTab(fx, fy, vpW, vpH);
            if (tabIdx >= 0) {
                if (sess.setTimelineZoomIndex(tabIdx, w, true)) {
                    s_input.pendingRebuild = true;
                }
                s_touch.mode = TouchMode::None;
            } else {
                s_touch.mode = TouchMode::Timeline;
                s_touch.activeId = t.identifier;
                sess.setTimelineInteractionState(true, true);
                const increation::HistoricalYear targetYear = sess.yearFromTimelineX(fx, vpW, vpH);
                if (targetYear != sess.currentYear() && sess.setYear(targetYear, w, false)) {
                    w.rebuildWorldGeometry(w.hero().pos.x, w.hero().pos.z);
                    s_input.pendingRebuild = true;
                }
            }
            return EM_TRUE;
        }

        // Invisible bottom-left virtual gamepad zone (left 42%, lower 50%, above timeline bar)
        if (cx <= cssW * 0.42f && cy >= cssH * 0.50f) {
            s_touch.mode = TouchMode::Stick;
            s_touch.activeId = t.identifier;
            s_touch.stickOriginCssX = cx;
            s_touch.stickOriginCssY = cy;
            s_touch.stickCurCssX = cx;
            s_touch.stickCurCssY = cy;
            encharted::ChartRenderer::setTouchMove(0.0f, 0.0f, false);
            return EM_TRUE;
        }

        // Elsewhere on map: 1-finger drag pan (or tap to inspect city if released without dragging)
        s_touch.mode = TouchMode::MapPan;
        s_touch.activeId = t.identifier;
        s_touch.panStartCssX = cx;
        s_touch.panStartCssY = cy;
        s_touch.panLastCssX  = cx;
        s_touch.panLastCssY  = cy;
        s_touch.panMoved = false;
        return EM_TRUE;
    };

    auto onTouchMove = [](int /*eventType*/, const EmscriptenTouchEvent* e, void* /*userData*/) -> EM_BOOL {
        if (!e || !s_input.session || !s_input.world || e->numTouches <= 0) return EM_FALSE;
        auto& sess = *s_input.session;
        auto& w    = *s_input.world;

        float cssW, cssH, vpW, vpH, sx, sy;
        getCanvasMetrics(cssW, cssH, vpW, vpH, sx, sy);

        if (e->numTouches >= 2) {
            const float x0 = static_cast<float>(e->touches[0].targetX);
            const float y0 = static_cast<float>(e->touches[0].targetY);
            const float x1 = static_cast<float>(e->touches[1].targetX);
            const float y1 = static_cast<float>(e->touches[1].targetY);
            const float midX = 0.5f * (x0 + x1);
            const float midY = 0.5f * (y0 + y1);
            const float dist = std::hypot(x1 - x0, y1 - y0);

            if (s_touch.mode != TouchMode::PinchZoom) {
                encharted::ChartRenderer::setTouchMove(0.0f, 0.0f, false);
                s_touch.mode = TouchMode::PinchZoom;
                s_touch.pinchLastMidX = midX;
                s_touch.pinchLastMidY = midY;
                s_touch.pinchLastDist = dist;
                return EM_TRUE;
            }

            const float dx = midX - s_touch.pinchLastMidX;
            const float dy = midY - s_touch.pinchLastMidY;
            encharted::ChartRenderer::panWorldByScreenDelta(dx, dy, cssH);

            if (s_touch.pinchLastDist > 8.0f && dist > 8.0f) {
                const float ratio = dist / s_touch.pinchLastDist;
                const float deltaZoom = -std::log(ratio) * 0.42f;
                encharted::ChartRenderer::addAtlasZoom(deltaZoom);
            }

            s_touch.pinchLastMidX = midX;
            s_touch.pinchLastMidY = midY;
            s_touch.pinchLastDist = dist;
            return EM_TRUE;
        }

        const auto& t = e->touches[0];
        const float cx = static_cast<float>(t.targetX);
        const float cy = static_cast<float>(t.targetY);
        const float fx = cx * sx;

        if (s_touch.mode == TouchMode::Stick) {
            updateStickVector(cx, cy);
        } else if (s_touch.mode == TouchMode::MapPan) {
            if (!s_touch.panMoved && std::hypot(cx - s_touch.panStartCssX, cy - s_touch.panStartCssY) > 10.0f) {
                s_touch.panMoved = true;
            }
            if (s_touch.panMoved) {
                encharted::ChartRenderer::panWorldByScreenDelta(cx - s_touch.panLastCssX, cy - s_touch.panLastCssY, cssH);
            }
            s_touch.panLastCssX = cx;
            s_touch.panLastCssY = cy;
        } else if (s_touch.mode == TouchMode::Timeline) {
            const increation::HistoricalYear targetYear = sess.yearFromTimelineX(fx, vpW, vpH);
            if (targetYear != sess.currentYear() && sess.setYear(targetYear, w, false)) {
                w.rebuildWorldGeometry(w.hero().pos.x, w.hero().pos.z);
                s_input.pendingRebuild = true;
            }
        } else if (s_touch.mode == TouchMode::DayNight) {
            w.setUseDayNightCycle(false);
            w.setTimeOfDay(increation::IncreationSession::timeOfDayFromSliderX(fx, vpW, vpH));
        }
        return EM_TRUE;
    };

    auto onTouchEnd = [](int /*eventType*/, const EmscriptenTouchEvent* e, void* /*userData*/) -> EM_BOOL {
        if (!e || !s_input.session || !s_input.world) return EM_FALSE;
        auto& sess = *s_input.session;
        auto& w    = *s_input.world;

        float cssW, cssH, vpW, vpH, sx, sy;
        getCanvasMetrics(cssW, cssH, vpW, vpH, sx, sy);

        // Count remaining active touches (isChanged == 0)
        int remainingIdx = -1;
        int remainingCount = 0;
        for (int i = 0; i < e->numTouches; ++i) {
            if (!e->touches[i].isChanged) {
                remainingIdx = i;
                ++remainingCount;
            }
        }

        if (remainingCount == 0) {
            if (s_touch.mode == TouchMode::MapPan && !s_touch.panMoved && e->numTouches > 0) {
                const float fx = static_cast<float>(e->touches[0].targetX) * sx;
                const float fy = static_cast<float>(e->touches[0].targetY) * sy;
                sess.tryInspectMapClick(fx, fy, vpW, vpH, w);
            }
            encharted::ChartRenderer::setTouchMove(0.0f, 0.0f, false);
            sess.setTimelineInteractionState(false, false);
            sess.setDayNightSliderInteractionState(false, false);
            s_touch.mode = TouchMode::None;
            s_touch.activeId = -1;
            s_touch.lastTouchEndTime = glfwGetTime();
        } else if (remainingCount == 1 && s_touch.mode == TouchMode::PinchZoom && remainingIdx >= 0) {
            // Smoothly hand off from 2-finger pinch to 1-finger pan without firing a tap
            const auto& rem = e->touches[remainingIdx];
            s_touch.mode = TouchMode::MapPan;
            s_touch.activeId = rem.identifier;
            s_touch.panLastCssX = static_cast<float>(rem.targetX);
            s_touch.panLastCssY = static_cast<float>(rem.targetY);
            s_touch.panMoved = true;
        }
        return EM_TRUE;
    };
#endif

    // Render the Day/Night slider, bottom timeline bar, active touch compass stick, and Ctrl+K Command Palette
    world.setCustomHudCallback([&](eatsbits::ui::BatchRenderer2D& overlay, float vpW, float vpH) {
        session.renderTimelineHud(overlay, vpW, vpH, world.activeLod(), world.timeOfDay());
#if defined(__EMSCRIPTEN__)
        if (s_touch.mode == TouchMode::Stick) {
            const float ox = s_touch.stickOriginCssX * s_touch.scaleX;
            const float oy = s_touch.stickOriginCssY * s_touch.scaleY;
            const float px = s_touch.stickCurCssX * s_touch.scaleX;
            const float py = s_touch.stickCurCssY * s_touch.scaleY;
            const float s  = 0.5f * (s_touch.scaleX + s_touch.scaleY);
            const float rBase = s_touch.stickRadiusCss * s;
            const float rPuck = 22.0f * s;
            const float tick  = 9.0f * s;
            // Translucent parchment/ink compass base + antique brass rim
            overlay.drawCircle(ox, oy, rBase, 0.09f, 0.07f, 0.05f, 0.48f, 40);
            overlay.drawCircleOutline(ox, oy, rBase, 0.90f, 0.68f, 0.25f, 0.65f, 2.0f * s, 40);
            // Cardinal compass ticks (N, S, W, E)
            overlay.drawLine(ox, oy - rBase + 4.0f * s, ox, oy - rBase + 4.0f * s + tick, 0.96f, 0.88f, 0.68f, 0.45f, 1.5f * s);
            overlay.drawLine(ox, oy + rBase - 4.0f * s, ox, oy + rBase - 4.0f * s - tick, 0.96f, 0.88f, 0.68f, 0.45f, 1.5f * s);
            overlay.drawLine(ox - rBase + 4.0f * s, oy, ox - rBase + 4.0f * s + tick, oy, 0.96f, 0.88f, 0.68f, 0.45f, 1.5f * s);
            overlay.drawLine(ox + rBase - 4.0f * s, oy, ox + rBase - 4.0f * s - tick, oy, 0.96f, 0.88f, 0.68f, 0.45f, 1.5f * s);
            // Warm brass thumb puck
            overlay.drawCircle(px, py, rPuck, 0.85f, 0.56f, 0.16f, 0.82f, 28);
            overlay.drawCircleOutline(px, py, rPuck, 0.99f, 0.93f, 0.76f, 0.90f, 2.0f * s, 28);
        }
#endif
        palette.render(overlay, vpW, vpH, static_cast<float>(glfwGetTime()));
    });
    s_input.currentCityIdx = 0;
    s_input.pendingRebuild = false;
    s_input.callbackInstalled = false;

    auto charHandler = [](GLFWwindow* /*win*/, unsigned int codepoint) {
        if (!s_input.palette || !s_input.session) return;
        s_input.palette->handleChar(codepoint, *s_input.session);
    };

    auto keyHandler = [](GLFWwindow* /*win*/, int key, int /*scancode*/, int action, int mods) {
        if (action != GLFW_PRESS && action != GLFW_REPEAT) return;
        if (!s_input.session || !s_input.world || !s_input.palette) return;
        auto& sess = *s_input.session;
        auto& pal = *s_input.palette;
        auto& w = *s_input.world;

        // Ctrl+K or Ctrl+P toggles the Historical Command Palette
        const bool ctrlOrCmd = (mods & (GLFW_MOD_CONTROL | GLFW_MOD_SUPER)) != 0;
        if (action == GLFW_PRESS && ctrlOrCmd && (key == GLFW_KEY_K || key == GLFW_KEY_P)) {
            pal.toggle(sess, w);
            return;
        }

        // When palette is open, route navigation/execution keys exclusively to it
        if (pal.isOpen()) {
            if (pal.handleKey(key, action, mods, sess, w)) {
                s_input.pendingRebuild = true;
            }
            return;
        }

        const bool shiftHeld = (mods & GLFW_MOD_SHIFT) != 0;
        const int32_t fineStep = shiftHeld ? 1 : 10;
        if (key == GLFW_KEY_ESCAPE && action == GLFW_PRESS && sess.isInspectionVisible()) {
            sess.clearInspection();
        } else if (key == GLFW_KEY_I && action == GLFW_PRESS) {
            if (sess.isInspectionVisible()) {
                sess.clearInspection();
            } else {
                sess.inspectNearestPoiToHero(w);
            }
        } else if (key == GLFW_KEY_M && action == GLFW_PRESS) {
            if (sess.toggleElevationReliefMode(w)) s_input.pendingRebuild = true;
        } else if (key == GLFW_KEY_B && action == GLFW_PRESS) {
            if (sess.toggleBorders(w)) s_input.pendingRebuild = true;
        } else if (key == GLFW_KEY_R && action == GLFW_PRESS) {
            if (sess.toggleRegionalLabelsClose(w)) s_input.pendingRebuild = true;
        } else if (key == GLFW_KEY_T && action == GLFW_PRESS) {
            sess.cycleTimeOfDayPreset(w);
        } else if (key == GLFW_KEY_LEFT_BRACKET || key == GLFW_KEY_MINUS || key == GLFW_KEY_KP_SUBTRACT) {
            if (sess.stepYear(-fineStep, w)) s_input.pendingRebuild = true;
        } else if (key == GLFW_KEY_RIGHT_BRACKET || key == GLFW_KEY_EQUAL || key == GLFW_KEY_KP_ADD) {
            if (sess.stepYear(+fineStep, w)) s_input.pendingRebuild = true;
        } else if (key == GLFW_KEY_COMMA) {
            if (sess.stepYear(-100, w)) s_input.pendingRebuild = true;
        } else if (key == GLFW_KEY_PERIOD) {
            if (sess.stepYear(+100, w)) s_input.pendingRebuild = true;
        } else if (key == GLFW_KEY_0 && action == GLFW_PRESS) {
            if (sess.setYear(-960, w, true)) {
                w.rebuildWorldGeometry(w.hero().pos.x, w.hero().pos.z);
                s_input.pendingRebuild = true;
            }
        } else if (key == GLFW_KEY_TAB && !sess.snapshot().activePois.empty()) {
            const bool shift = (mods & GLFW_MOD_SHIFT) != 0;
            const size_t n = sess.snapshot().activePois.size();
            s_input.currentCityIdx = shift ? ((s_input.currentCityIdx + n - 1) % n) : ((s_input.currentCityIdx + 1) % n);
            if (sess.fastTravelToPoiIndex(s_input.currentCityIdx, w)) {
                s_input.pendingRebuild = true;
            }
        } else if (action == GLFW_PRESS) {
            int cityIdx = -1;
            if (key >= GLFW_KEY_1 && key <= GLFW_KEY_9) cityIdx = key - GLFW_KEY_1;
            else if (key >= GLFW_KEY_KP_1 && key <= GLFW_KEY_KP_9) cityIdx = key - GLFW_KEY_KP_1;
            else if (key >= GLFW_KEY_F1 && key <= GLFW_KEY_F9) cityIdx = key - GLFW_KEY_F1;

            if (cityIdx >= 0) {
                s_input.currentCityIdx = static_cast<size_t>(cityIdx);
                if (sess.fastTravelToPoiIndex(s_input.currentCityIdx, w)) {
                    s_input.pendingRebuild = true;
                }
            }
        }
    };

#if defined(__EMSCRIPTEN__)
    static bool draggingTimeline = false;
    static bool draggingDayNight = false;
    static bool prevMouseDown = false;
#else
    bool draggingTimeline = false;
    bool draggingDayNight = false;
    bool prevMouseDown = false;
#endif

    auto frameCallback = [&](GLFWwindow* window, encharted::ChartWorld& w, float /*dt*/) -> bool {
        if (!s_input.callbackInstalled) {
            s_input.window = window;
            glfwSetKeyCallback(window, keyHandler);
            glfwSetCharCallback(window, charHandler);
#if defined(__EMSCRIPTEN__)
            emscripten_set_touchstart_callback("#canvas", nullptr, EM_TRUE, onTouchStart);
            emscripten_set_touchmove_callback("#canvas", nullptr, EM_TRUE, onTouchMove);
            emscripten_set_touchend_callback("#canvas", nullptr, EM_TRUE, onTouchEnd);
            emscripten_set_touchcancel_callback("#canvas", nullptr, EM_TRUE, onTouchEnd);
#endif
            s_input.callbackInstalled = true;
        }

#if defined(__EMSCRIPTEN__)
        // While touch is active (or right after release), skip desktop mouse polling to avoid synthetic double-clicks
        if (s_touch.mode != TouchMode::None || (glfwGetTime() - s_touch.lastTouchEndTime) < 0.25) {
            if (session.enforceWorldBoundsAndWrap(w)) {
                s_input.pendingRebuild = true;
            }
            const bool rebuild = s_input.pendingRebuild;
            s_input.pendingRebuild = false;
            return rebuild;
        }
#endif

        // Interactive mouse handling for Command Palette, Day/Night slider & bottom parchment timeline bar
        double rawX = 0.0, rawY = 0.0;
        int winW = 1, winH = 1, fbW = 1, fbH = 1;
        glfwGetCursorPos(window, &rawX, &rawY);
        glfwGetWindowSize(window, &winW, &winH);
        glfwGetFramebufferSize(window, &fbW, &fbH);
        const float scaleX = (winW > 0) ? (static_cast<float>(fbW) / static_cast<float>(winW)) : 1.0f;
        const float scaleY = (winH > 0) ? (static_cast<float>(fbH) / static_cast<float>(winH)) : 1.0f;
        const float mx = static_cast<float>(rawX) * scaleX;
        const float my = static_cast<float>(rawY) * scaleY;
        const float vpW = static_cast<float>(std::max(1, fbW));
        const float vpH = static_cast<float>(std::max(1, fbH));
        const bool mouseDown = (glfwGetMouseButton(window, GLFW_MOUSE_BUTTON_LEFT) == GLFW_PRESS);

        if (palette.isOpen()) {
            draggingTimeline = false;
            draggingDayNight = false;
            session.setTimelineInteractionState(false, false);
            session.setDayNightSliderInteractionState(false, false);
            session.clearMapHover();
            palette.handleMouseMove(mx, my, vpW, vpH);
            if (mouseDown && !prevMouseDown) {
                if (palette.handleMouseClick(mx, my, vpW, vpH, session, w)) {
                    s_input.pendingRebuild = true;
                }
            }
            prevMouseDown = mouseDown;
        } else {
            const bool hoveredTimeline = increation::IncreationSession::isPointInTimelineBar(mx, my, vpW, vpH);
            const bool hoveredDayNight = increation::IncreationSession::isPointInDayNightSlider(mx, my, vpW, vpH);
            const bool justPressed = (mouseDown && !prevMouseDown);
            if (justPressed) {
                if (session.handleChronicleCardClick(mx, my, vpW, vpH)) {
                    draggingTimeline = false;
                    draggingDayNight = false;
                } else if (hoveredDayNight) {
                    draggingDayNight = true;
                    draggingTimeline = false;
                } else if (hoveredTimeline) {
                    const int tabIdx = session.hitTestTimelineZoomTab(mx, my, vpW, vpH);
                    if (tabIdx >= 0) {
                        if (session.setTimelineZoomIndex(tabIdx, w, true)) {
                            s_input.pendingRebuild = true;
                        }
                        draggingTimeline = false;
                    } else {
                        draggingTimeline = true;
                    }
                    draggingDayNight = false;
                } else {
                    draggingTimeline = false;
                    draggingDayNight = false;
                    const bool shiftHeld = (glfwGetKey(window, GLFW_KEY_LEFT_SHIFT) == GLFW_PRESS ||
                                            glfwGetKey(window, GLFW_KEY_RIGHT_SHIFT) == GLFW_PRESS);
                    if (shiftHeld) {
                        if (session.fastTravelToMapClick(mx, my, vpW, vpH, w)) {
                            s_input.pendingRebuild = true;
                        }
                    } else {
                        session.tryInspectMapClick(mx, my, vpW, vpH, w);
                    }
                }
            } else if (!mouseDown) {
                draggingTimeline = false;
                draggingDayNight = false;
            }
            prevMouseDown = mouseDown;
            session.setTimelineInteractionState(hoveredTimeline, draggingTimeline);
            session.setDayNightSliderInteractionState(hoveredDayNight, draggingDayNight);

            if (hoveredTimeline || hoveredDayNight || draggingTimeline || draggingDayNight) {
                session.clearMapHover();
            } else {
                session.updateMapHover(mx, my, vpW, vpH, w);
            }

            if (draggingDayNight) {
                w.setUseDayNightCycle(false);
                w.setTimeOfDay(increation::IncreationSession::timeOfDayFromSliderX(mx, vpW, vpH));
            }

            if (draggingTimeline) {
                const increation::HistoricalYear targetYear =
                    session.yearFromTimelineX(mx, vpW, vpH);
                if (targetYear != session.currentYear()) {
                    if (session.setYear(targetYear, w, false)) {
                        w.rebuildWorldGeometry(w.hero().pos.x, w.hero().pos.z);
                        s_input.pendingRebuild = true;
                    }
                }
            }
        }

        if (session.enforceWorldBoundsAndWrap(w)) {
            s_input.pendingRebuild = true;
        }

        const bool rebuild = s_input.pendingRebuild;
        s_input.pendingRebuild = false;
        return rebuild;
    };

    return encharted::ChartRenderer::runInteractiveWindow(
        world, scriptEngine, scriptPath, foley, width, height, frameCallback
    );
}
