#include "increation/increation_session.hpp"
#include "increation/command_palette.hpp"
#include "encharted/audio_foley.hpp"
#include "encharted/chart_renderer.hpp"
#include <GLFW/glfw3.h>
#include <filesystem>
#include <iostream>
#include <string>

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

    // Render the Day/Night slider, bottom timeline bar, and the Ctrl+K Command Palette on top
    world.setCustomHudCallback([&](eatsbits::ui::BatchRenderer2D& overlay, float vpW, float vpH) {
        session.renderTimelineHud(overlay, vpW, vpH, world.activeLod(), world.timeOfDay());
        palette.render(overlay, vpW, vpH, static_cast<float>(glfwGetTime()));
    });

    struct InputState {
        increation::IncreationSession* session{nullptr};
        increation::CommandPalette* palette{nullptr};
        encharted::ChartWorld* world{nullptr};
        size_t currentCityIdx{0};
        bool pendingRebuild{false};
        bool callbackInstalled{false};
    };
    static InputState s_input{};
    s_input.session = &session;
    s_input.palette = &palette;
    s_input.world = &world;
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
            glfwSetKeyCallback(window, keyHandler);
            glfwSetCharCallback(window, charHandler);
            s_input.callbackInstalled = true;
        }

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
