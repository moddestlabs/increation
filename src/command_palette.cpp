#include "increation/command_palette.hpp"
#include "eatsbits/ui/glyph/vector_font.hpp"
#include <GLFW/glfw3.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <optional>

namespace increation {

namespace {

std::string toLowerCopy(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

// Simple fuzzy + substring scorer (higher is better, <0 = no match)
int scoreMatch(const std::string& haystack, const std::string& queryLower) {
    if (queryLower.empty()) return 100;
    const std::string h = toLowerCopy(haystack);
    if (h == queryLower) return 500;
    const size_t pos = h.find(queryLower);
    if (pos != std::string::npos) {
        return (pos == 0) ? 400 : (300 - static_cast<int>(pos));
    }
    // Ordered subsequence fuzzy match
    size_t qi = 0;
    int score = 120;
    for (size_t hi = 0; hi < h.size() && qi < queryLower.size(); ++hi) {
        if (h[hi] == queryLower[qi]) {
            ++qi;
            score += 8;
        }
    }
    return (qi == queryLower.size()) ? score : -1;
}

std::optional<HistoricalYear> parseDirectYearQuery(const std::string& q) {
    std::string trimmed;
    for (char c : q) {
        if (!std::isspace(static_cast<unsigned char>(c))) {
            trimmed.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
        }
    }
    if (trimmed.empty()) return std::nullopt;

    bool isBce = false;
    if (trimmed.size() > 3 && trimmed.substr(trimmed.size() - 3) == "bce") {
        isBce = true;
        trimmed.resize(trimmed.size() - 3);
    } else if (trimmed.size() > 2 && trimmed.substr(trimmed.size() - 2) == "bc") {
        isBce = true;
        trimmed.resize(trimmed.size() - 2);
    } else if (trimmed.size() > 2 && trimmed.substr(trimmed.size() - 2) == "ce") {
        trimmed.resize(trimmed.size() - 2);
    } else if (trimmed.size() > 2 && trimmed.substr(trimmed.size() - 2) == "ad") {
        trimmed.resize(trimmed.size() - 2);
    }

    if (trimmed.empty()) return std::nullopt;
    size_t idx = 0;
    bool neg = false;
    if (trimmed[0] == '-') {
        neg = true;
        idx = 1;
    } else if (trimmed[0] == '+') {
        idx = 1;
    }
    if (idx >= trimmed.size()) return std::nullopt;
    for (size_t i = idx; i < trimmed.size(); ++i) {
        if (!std::isdigit(static_cast<unsigned char>(trimmed[i]))) return std::nullopt;
    }
    int val = 0;
    try {
        val = std::stoi(trimmed.substr(idx));
    } catch (...) {
        return std::nullopt;
    }
    if (neg || isBce) val = -val;
    if (val == 0) val = 1;
    return std::clamp(val, -3000, 600);
}

} // namespace

CommandPalette::DialogRect CommandPalette::computeRect(float vpW, float vpH, size_t itemCount) noexcept {
    DialogRect r{};
    r.w = std::min(580.0f, vpW - 48.0f);
    r.rowH = 38.0f;
    r.maxVisible = 8;
    const int visible = std::min(r.maxVisible, static_cast<int>(std::max<size_t>(1, itemCount)));
    r.h = 64.0f + static_cast<float>(visible) * r.rowH + 26.0f;
    r.x = (vpW - r.w) * 0.5f;
    r.y = std::max(68.0f, (vpH - r.h) * 0.30f);
    r.listY = r.y + 56.0f;
    return r;
}

void CommandPalette::open(const IncreationSession& session, eatscharted::ChartWorld& world) {
    open_ = true;
    query_.clear();
    selectedIdx_ = 0;
    scrollOffset_ = 0;
    world.setInputCaptured(true);
    rebuildFilteredEntries(session);
}

void CommandPalette::close(eatscharted::ChartWorld& world) noexcept {
    open_ = false;
    world.setInputCaptured(false);
}

void CommandPalette::toggle(const IncreationSession& session, eatscharted::ChartWorld& world) {
    if (open_) {
        close(world);
    } else {
        open(session, world);
    }
}

void CommandPalette::rebuildFilteredEntries(const IncreationSession& session) {
    struct Scored {
        int score;
        PaletteEntry entry;
    };
    std::vector<Scored> candidates;
    const std::string qLower = toLowerCopy(query_);

    // 1. Direct year jump if the user typed a year (e.g. "-218", "79", "330 ce", "218 bce")
    if (auto directYear = parseDirectYearQuery(query_); directYear.has_value()) {
        const HistoricalYear y = *directYear;
        PaletteEntry e{};
        e.category = "YEAR";
        e.title = "Jump to Year " + IncreationSession::formatYear(y);
        e.subtitle = "Scrub historical timeline directly to " + IncreationSession::formatYear(y);
        e.shortcut = "Enter";
        e.action = [y](IncreationSession& sess, eatscharted::ChartWorld& w) {
            if (sess.setYear(y, w, true)) {
                w.rebuildWorldGeometry(w.hero().pos.x, w.hero().pos.z);
                return true;
            }
            return false;
        };
        candidates.push_back({999, std::move(e)});
    }

    // 2. Active Historical Cities / Locales
    const auto& pois = session.snapshot().activePois;
    for (size_t i = 0; i < pois.size(); ++i) {
        const auto& poi = pois[i];
        const std::string searchStr = poi.state.name + " " + poi.state.subtitle + " " + poi.id + " " + poi.state.scriptureRef;
        const int s = scoreMatch(searchStr, qLower);
        if (s < 0) continue;

        PaletteEntry e{};
        e.category = "CITY";
        e.title = poi.state.name;
        e.subtitle = poi.state.subtitle;
        if (i < 9) e.shortcut = std::to_string(i + 1);
        const std::string poiId = poi.id;
        e.action = [poiId](IncreationSession& sess, eatscharted::ChartWorld& w) {
            return sess.fastTravelToPoiId(poiId, w);
        };
        candidates.push_back({s + 30, std::move(e)});
    }

    // 3. Biblical & Worldwide Historical Events (jumps BOTH camera & timeline year!)
    for (const auto& ev : session.chronicle().events()) {
        const std::string searchStr = ev.title + " " + ev.region + " " + ev.scriptureRef + " " + ev.summary + " " + IncreationSession::formatYear(ev.year);
        const int s = scoreMatch(searchStr, qLower);
        if (s < 0) continue;

        PaletteEntry e{};
        e.category = ev.isWorldwide ? "WORLD" : "EVENT";
        e.title = ev.title;
        e.subtitle = ev.scriptureRef.empty() ? ev.region : (ev.scriptureRef + "  |  " + ev.region);
        e.shortcut = IncreationSession::formatYear(ev.year);
        const HistoricalEvent evCopy = ev;
        e.action = [evCopy](IncreationSession& sess, eatscharted::ChartWorld& w) {
            return sess.jumpToEvent(evCopy, w);
        };
        candidates.push_back({s + 24, std::move(e)});
    }

    // 4. Historical & Biblical Journeys (Abraham, Exodus, Paul)
    for (const auto& rt : session.chronicle().routes()) {
        if (!rt.isJourney) continue;
        const std::string searchStr = rt.name + " " + rt.scriptureRef + " " + rt.historicalNote + " journey";
        const int s = scoreMatch(searchStr, qLower);
        if (s < 0) continue;

        PaletteEntry e{};
        e.category = "JOURNEY";
        e.title = rt.name;
        e.subtitle = rt.scriptureRef.empty() ? rt.historicalNote : rt.scriptureRef;
        e.shortcut = IncreationSession::formatYear(rt.startYear);
        const TradeRouteEdge rtCopy = rt;
        e.action = [rtCopy](IncreationSession& sess, eatscharted::ChartWorld& w) {
            return sess.jumpToJourney(rtCopy, w);
        };
        candidates.push_back({s + 28, std::move(e)});
    }

    // 5. Timeline Era Zoom Ranges
    for (int zi = 0; zi < IncreationSession::kTimelineZoomCount; ++zi) {
        const auto& zr = IncreationSession::timelineZoomRange(zi);
        const std::string searchStr = std::string("zoom timeline focus ") + zr.label + " " + zr.shortLabel;
        const int s = scoreMatch(searchStr, qLower);
        if (s < 0) continue;

        PaletteEntry e{};
        e.category = "ZOOM";
        e.title = std::string("Focus Timeline: ") + zr.label;
        e.subtitle = "Adjust timeline scrubber scale to this historical era";
        e.shortcut = zr.shortLabel;
        e.action = [zi](IncreationSession& sess, eatscharted::ChartWorld& w) {
            return sess.setTimelineZoomIndex(zi, w, true);
        };
        candidates.push_back({s + 8, std::move(e)});
    }

    // 6. Historical Era Bookmarks
    struct EraBookmark {
        HistoricalYear year;
        const char* title;
        const char* subtitle;
    };
    static constexpr EraBookmark kEras[] = {
        {-3000, "Early Ancient World (Sumer & Egypt)",  "3000 BCE - Ziggurat of Ur & Early Dynastic Memphis"},
        {-2091, "Patriarchal Era (Abraham)",            "2091 BCE - Ur to Haran, Shechem, Hebron & Egypt"},
        {-1446, "The Exodus & Mount Sinai",             "1446 BCE - Goshen across Sinai to Jericho"},
        { -960, "United Monarchy (Solomon's Temple)",   "960 BCE - First Temple rises in Jerusalem"},
        { -722, "Divided Kingdom (Assyrian Conquest)",  "722 BCE - Nineveh & Fall of Samaria"},
        { -586, "Babylonian Exile",                     "586 BCE - Fall of Jerusalem & Ishtar Gate of Babylon"},
        { -516, "Persian Return & Second Temple",       "516 BCE - Susa, Royal Road & Rebuilt Temple"},
        { -332, "Hellenistic Age (Alexander)",          "332 BCE - Alexandria, Pharos Lighthouse & Septuagint"},
        {   30, "1st Century CE (Gospels & Acts)",      "30 CE - Galilee, Jerusalem & Herod's Temple"},
        {   52, "Paul's Missionary Journeys",           "52 CE - Antioch, Ephesus, Athens, Corinth & Rome"},
        {   70, "Siege of Jerusalem (70 CE)",           "70 CE - Destruction of the Second Temple"},
        {   79, "Eruption of Mount Vesuvius",           "79 CE - Pompeii buried in volcanic ash"},
    };
    for (const auto& era : kEras) {
        const std::string searchStr = std::string(era.title) + " " + era.subtitle + " " + IncreationSession::formatYear(era.year);
        const int s = scoreMatch(searchStr, qLower);
        if (s < 0) continue;

        PaletteEntry e{};
        e.category = "ERA";
        e.title = era.title;
        e.subtitle = era.subtitle;
        e.shortcut = IncreationSession::formatYear(era.year);
        const HistoricalYear targetY = era.year;
        e.action = [targetY](IncreationSession& sess, eatscharted::ChartWorld& w) {
            if (sess.setYear(targetY, w, true)) {
                w.rebuildWorldGeometry(w.hero().pos.x, w.hero().pos.z);
                return true;
            }
            return false;
        };
        candidates.push_back({s + 10, std::move(e)});
    }

    // 7. Quick View & Lighting Commands
    {
        struct TimePreset {
            const char* keywords;
            const char* title;
            const char* subtitle;
            const char* shortcut;
            float timeOfDay;
        };
        static constexpr TimePreset kTimePresets[] = {
            {"Daylight Noon Sun Morning Day Lighting", "Lighting: Cartographer's Noon (Day)", "Set manual lighting to bright midday sun", "12:00", 0.50f},
            {"Golden Dusk Sunset Evening Lighting",    "Lighting: Golden Dusk",               "Set manual lighting to warm golden-hour sunset", "18:00", 0.75f},
            {"Night Midnight Starlit Moon Darkness",   "Lighting: Starlit Midnight (Night)",  "Set manual lighting to starlit night with city glow", "00:00", 0.00f},
            {"Dawn Sunrise Morning Lighting",          "Lighting: Golden Dawn",               "Set manual lighting to early morning sunrise", "06:00", 0.25f},
        };
        for (const auto& tp : kTimePresets) {
            const int s = scoreMatch(tp.keywords, qLower);
            if (s < 0) continue;
            PaletteEntry e{};
            e.category = "VIEW";
            e.title = tp.title;
            e.subtitle = tp.subtitle;
            e.shortcut = tp.shortcut;
            const float targetT = tp.timeOfDay;
            e.action = [targetT](IncreationSession&, eatscharted::ChartWorld& w) {
                w.setUseDayNightCycle(false);
                w.setTimeOfDay(targetT);
                return false;
            };
            candidates.push_back({s, std::move(e)});
        }
    }
    {
        const int s = scoreMatch("Toggle Political Borders Frontiers Lines Map", qLower);
        if (s >= 0) {
            PaletteEntry e{};
            e.category = "VIEW";
            e.title = session.showBorders() ? "Hide Political Borders" : "Show Political Borders";
            e.subtitle = "Toggle empire frontier dash-dot lines & edge tints";
            e.shortcut = "B";
            e.action = [](IncreationSession& sess, eatscharted::ChartWorld& w) {
                return sess.toggleBorders(w);
            };
            candidates.push_back({s, std::move(e)});
        }
    }
    {
        const int s = scoreMatch("Toggle Regional Names Empire Labels Close Zoom Clutter", qLower);
        if (s >= 0) {
            PaletteEntry e{};
            e.category = "VIEW";
            e.title = session.showRegionalLabelsClose()
                ? "Hide Regional Names at Close Zoom"
                : "Show Regional Names at Close Zoom";
            e.subtitle = "Keep macro realm banners (e.g. Kingdom of Israel) hidden when zoomed in";
            e.shortcut = "R";
            e.action = [](IncreationSession& sess, eatscharted::ChartWorld& w) {
                return sess.toggleRegionalLabelsClose(w);
            };
            candidates.push_back({s, std::move(e)});
        }
    }
    {
        const int s = scoreMatch("Cycle Weather Rain Storm Clear", qLower);
        if (s >= 0) {
            PaletteEntry e{};
            e.category = "VIEW";
            e.title = "Cycle Weather";
            e.subtitle = "Step through Clear, Rain, Storm, Snow & Sandstorm";
            e.shortcut = "Y";
            e.action = [](IncreationSession&, eatscharted::ChartWorld& w) {
                const uint8_t nextW = (static_cast<uint8_t>(w.weather().type) + 1u) % 8u;
                w.setWeatherType(static_cast<eatscharted::WeatherType>(nextW), 1.0f);
                return false;
            };
            candidates.push_back({s, std::move(e)});
        }
    }

    std::stable_sort(candidates.begin(), candidates.end(), [](const Scored& a, const Scored& b) {
        return a.score > b.score;
    });

    filtered_.clear();
    filtered_.reserve(candidates.size());
    for (auto& c : candidates) {
        filtered_.push_back(std::move(c.entry));
    }

    if (filtered_.empty()) {
        selectedIdx_ = 0;
        scrollOffset_ = 0;
    } else {
        selectedIdx_ = std::clamp(selectedIdx_, 0, static_cast<int>(filtered_.size()) - 1);
        scrollOffset_ = std::clamp(scrollOffset_, 0, std::max(0, static_cast<int>(filtered_.size()) - 8));
    }
}

void CommandPalette::handleChar(unsigned int codepoint, const IncreationSession& session) {
    if (!open_) return;
    if (codepoint >= 32u && codepoint < 127u && query_.size() < 48u) {
        query_.push_back(static_cast<char>(codepoint));
        selectedIdx_ = 0;
        scrollOffset_ = 0;
        rebuildFilteredEntries(session);
    }
}

bool CommandPalette::executeSelected(IncreationSession& session, eatscharted::ChartWorld& world) {
    if (filtered_.empty() || selectedIdx_ < 0 || selectedIdx_ >= static_cast<int>(filtered_.size())) {
        close(world);
        return false;
    }
    auto fn = filtered_[static_cast<size_t>(selectedIdx_)].action;
    close(world);
    return fn ? fn(session, world) : false;
}

bool CommandPalette::handleKey(int key, int action, int /*mods*/, IncreationSession& session, eatscharted::ChartWorld& world) {
    if (!open_) return false;
    if (action != GLFW_PRESS && action != GLFW_REPEAT) return false;

    if (key == GLFW_KEY_ESCAPE) {
        close(world);
        return false;
    }
    if (key == GLFW_KEY_BACKSPACE) {
        if (!query_.empty()) {
            query_.pop_back();
            selectedIdx_ = 0;
            scrollOffset_ = 0;
            rebuildFilteredEntries(session);
        }
        return false;
    }
    if (key == GLFW_KEY_DOWN && !filtered_.empty()) {
        selectedIdx_ = (selectedIdx_ + 1) % static_cast<int>(filtered_.size());
        if (selectedIdx_ < scrollOffset_) scrollOffset_ = selectedIdx_;
        if (selectedIdx_ >= scrollOffset_ + 8) scrollOffset_ = selectedIdx_ - 7;
        return false;
    }
    if (key == GLFW_KEY_UP && !filtered_.empty()) {
        const int n = static_cast<int>(filtered_.size());
        selectedIdx_ = (selectedIdx_ + n - 1) % n;
        if (selectedIdx_ < scrollOffset_) scrollOffset_ = selectedIdx_;
        if (selectedIdx_ >= scrollOffset_ + 8) scrollOffset_ = selectedIdx_ - 7;
        return false;
    }
    if (key == GLFW_KEY_ENTER || key == GLFW_KEY_KP_ENTER) {
        return executeSelected(session, world);
    }
    return false;
}

void CommandPalette::handleMouseMove(float mx, float my, float vpW, float vpH) {
    if (!open_ || filtered_.empty()) return;
    const auto r = computeRect(vpW, vpH, filtered_.size());
    if (mx >= r.x + 8.0f && mx <= r.x + r.w - 8.0f && my >= r.listY) {
        const int rel = static_cast<int>((my - r.listY) / r.rowH);
        const int idx = scrollOffset_ + rel;
        if (rel >= 0 && rel < r.maxVisible && idx < static_cast<int>(filtered_.size())) {
            selectedIdx_ = idx;
        }
    }
}

bool CommandPalette::handleMouseClick(float mx, float my, float vpW, float vpH,
                                      IncreationSession& session, eatscharted::ChartWorld& world) {
    if (!open_) return false;
    const auto r = computeRect(vpW, vpH, filtered_.size());
    const bool inside = (mx >= r.x && mx <= r.x + r.w && my >= r.y && my <= r.y + r.h);
    if (!inside) {
        close(world);
        return false;
    }
    if (my >= r.listY && !filtered_.empty()) {
        const int rel = static_cast<int>((my - r.listY) / r.rowH);
        const int idx = scrollOffset_ + rel;
        if (rel >= 0 && rel < r.maxVisible && idx < static_cast<int>(filtered_.size())) {
            selectedIdx_ = idx;
            return executeSelected(session, world);
        }
    }
    return false;
}

void CommandPalette::render(eatsbits::ui::BatchRenderer2D& overlay, float vpW, float vpH, float timeSec) const {
    if (!open_) return;

    // Soft dimming scrim behind palette
    overlay.drawRect(0.0f, 0.0f, vpW, vpH, 0.04f, 0.03f, 0.02f, 0.45f);

    const auto r = computeRect(vpW, vpH, filtered_.size());

    // Antique espresso-vellum panel with gilded brass outline
    overlay.drawRoundedRect(r.x, r.y, r.w, r.h, 10.0f, 0.11f, 0.085f, 0.06f, 0.96f);
    overlay.drawRoundedRectOutline(r.x, r.y, r.w, r.h, 10.0f, 0.88f, 0.72f, 0.40f, 0.96f, 1.8f);

    // Search input box
    const float inX = r.x + 12.0f;
    const float inY = r.y + 12.0f;
    const float inW = r.w - 24.0f;
    const float inH = 34.0f;
    overlay.drawRoundedRect(inX, inY, inW, inH, 6.0f, 0.07f, 0.055f, 0.04f, 0.95f);
    overlay.drawRoundedRectOutline(inX, inY, inW, inH, 6.0f, 0.72f, 0.58f, 0.34f, 0.85f, 1.2f);

    if (query_.empty()) {
        eatsbits::ui::glyph::drawVectorText(
            overlay, inX + 12.0f, inY + 10.0f, 13.5f,
            "Jump to city, era, or year (e.g. Rome, Giza, 79 CE, -218)...",
            0.58f, 0.52f, 0.42f, 0.85f
        );
    } else {
        eatsbits::ui::glyph::drawVectorText(
            overlay, inX + 12.0f, inY + 10.0f, 14.0f,
            query_, 0.98f, 0.90f, 0.72f, 1.0f
        );
    }

    // Blinking gilded caret
    if (std::fmod(timeSec, 1.0f) < 0.55f) {
        const float qW = query_.empty() ? 0.0f : eatsbits::ui::glyph::getVectorTextWidth(14.0f, query_);
        const float cx = inX + 12.0f + qW + 2.0f;
        overlay.drawLine(cx, inY + 8.0f, cx, inY + inH - 8.0f, 0.98f, 0.84f, 0.40f, 0.95f, 1.8f);
    }

    // Filtered result rows
    if (filtered_.empty()) {
        eatsbits::ui::glyph::drawVectorText(
            overlay, r.x + 20.0f, r.listY + 11.0f, 13.0f,
            "No matching locales, eras, or commands.",
            0.70f, 0.62f, 0.50f, 0.90f
        );
    } else {
        const int endIdx = std::min(static_cast<int>(filtered_.size()), scrollOffset_ + r.maxVisible);
        for (int i = scrollOffset_; i < endIdx; ++i) {
            const auto& item = filtered_[static_cast<size_t>(i)];
            const float rowY = r.listY + static_cast<float>(i - scrollOffset_) * r.rowH;
            const bool isSel = (i == selectedIdx_);

            if (isSel) {
                overlay.drawRoundedRect(r.x + 10.0f, rowY + 2.0f, r.w - 20.0f, r.rowH - 4.0f, 6.0f,
                                        0.30f, 0.22f, 0.13f, 0.92f);
                overlay.drawRoundedRectOutline(r.x + 10.0f, rowY + 2.0f, r.w - 20.0f, r.rowH - 4.0f, 6.0f,
                                               0.92f, 0.76f, 0.38f, 0.85f, 1.2f);
            }

            // Category pill
            float badgeR = 0.65f, badgeG = 0.48f, badgeB = 0.24f;
            if (item.category == "CITY")         { badgeR = 0.24f; badgeG = 0.46f; badgeB = 0.36f; }
            else if (item.category == "EVENT")   { badgeR = 0.58f; badgeG = 0.36f; badgeB = 0.16f; }
            else if (item.category == "WORLD")   { badgeR = 0.18f; badgeG = 0.46f; badgeB = 0.52f; }
            else if (item.category == "JOURNEY") { badgeR = 0.48f; badgeG = 0.28f; badgeB = 0.54f; }
            else if (item.category == "ZOOM")    { badgeR = 0.28f; badgeG = 0.38f; badgeB = 0.52f; }
            else if (item.category == "ERA")     { badgeR = 0.56f; badgeG = 0.24f; badgeB = 0.30f; }
            else if (item.category == "YEAR")    { badgeR = 0.64f; badgeG = 0.48f; badgeB = 0.16f; }
            overlay.drawRoundedRect(r.x + 16.0f, rowY + 10.0f, 52.0f, 18.0f, 4.0f, badgeR, badgeG, badgeB, 0.92f);
            eatsbits::ui::glyph::drawVectorText(overlay, r.x + 20.0f, rowY + 14.0f, 9.0f, item.category, 0.96f, 0.92f, 0.82f, 1.0f);

            // Title & subtitle
            eatsbits::ui::glyph::drawVectorText(
                overlay, r.x + 76.0f, rowY + 6.0f, 13.0f, item.title,
                isSel ? 1.0f : 0.92f, isSel ? 0.92f : 0.84f, isSel ? 0.66f : 0.68f, 1.0f
            );
            eatsbits::ui::glyph::drawVectorText(
                overlay, r.x + 76.0f, rowY + 22.0f, 10.0f, item.subtitle,
                0.72f, 0.66f, 0.54f, 0.92f
            );

            // Right shortcut / year badge
            if (!item.shortcut.empty()) {
                const float sw = eatsbits::ui::glyph::getVectorTextWidth(10.5f, item.shortcut);
                eatsbits::ui::glyph::drawVectorText(
                    overlay, r.x + r.w - sw - 20.0f, rowY + 13.0f, 10.5f, item.shortcut,
                    0.86f, 0.74f, 0.46f, 0.92f
                );
            }
        }
    }

    // Footer hint
    eatsbits::ui::glyph::drawVectorText(
        overlay, r.x + 16.0f, r.y + r.h - 18.0f, 9.5f,
        "Up/Down: Navigate   Enter: Go   Esc: Close   Ctrl+K: Toggle",
        0.64f, 0.58f, 0.46f, 0.90f
    );
}

} // namespace increation
