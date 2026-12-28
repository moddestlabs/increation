#ifndef INCREATION_COMMAND_PALETTE_HPP
#define INCREATION_COMMAND_PALETTE_HPP

#include "increation/increation_session.hpp"
#include "eatsbits/ui/batch_renderer_2d.hpp"
#include <functional>
#include <string>
#include <vector>

namespace increation {

struct PaletteEntry {
    std::string category;  // "CITY", "ERA", "YEAR", "VIEW"
    std::string title;
    std::string subtitle;
    std::string shortcut;
    std::function<bool(IncreationSession&, eatscharted::ChartWorld&)> action;
};

/**
 * Keyboard-first, searchable Command Palette for Increation (Ctrl+K / Ctrl+P).
 * Supports instant fast-travel to historical locales, jumping to era bookmarks,
 * typing arbitrary years (e.g. "218 bce", "79", "537 ce"), and quick map actions.
 */
class CommandPalette {
public:
    CommandPalette() = default;

    void open(const IncreationSession& session, eatscharted::ChartWorld& world);
    void close(eatscharted::ChartWorld& world) noexcept;
    void toggle(const IncreationSession& session, eatscharted::ChartWorld& world);
    [[nodiscard]] bool isOpen() const noexcept { return open_; }

    void handleChar(unsigned int codepoint, const IncreationSession& session);
    bool handleKey(int key, int action, int mods, IncreationSession& session, eatscharted::ChartWorld& world);
    bool handleMouseClick(float mx, float my, float vpW, float vpH, IncreationSession& session, eatscharted::ChartWorld& world);
    void handleMouseMove(float mx, float my, float vpW, float vpH);

    void render(eatsbits::ui::BatchRenderer2D& overlay, float vpW, float vpH, float timeSec) const;

private:
    void rebuildFilteredEntries(const IncreationSession& session);
    bool executeSelected(IncreationSession& session, eatscharted::ChartWorld& world);

    struct DialogRect {
        float x{0.0f}, y{0.0f}, w{0.0f}, h{0.0f};
        float listY{0.0f}, rowH{38.0f};
        int maxVisible{8};
    };
    [[nodiscard]] static DialogRect computeRect(float vpW, float vpH, size_t itemCount) noexcept;

    bool open_{false};
    std::string query_;
    std::vector<PaletteEntry> filtered_;
    int selectedIdx_{0};
    int scrollOffset_{0};
};

} // namespace increation

#endif // INCREATION_COMMAND_PALETTE_HPP
