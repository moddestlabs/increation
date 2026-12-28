#pragma once

#include <cstdint>
#include <string_view>
#include "eatsbits/ui/batch_renderer_2d.hpp"
#include "eatsbits/ui/theme.hpp"

namespace eatsbits::ui::glyph {

/**
 * @brief Pre-baked 4-bit Anti-Aliased Dual-Strike Terminus Monospace Font Renderer.
 *
 * Uses the bundled 8x18 and 6x12 Terminus bitmap strikes (ASCII 32..126, SIL OFL 1.1)
 * packed into a single 256x212 R8Unorm GPU texture (~54 KB VRAM, ~14.6 KB .rodata).
 * Built-in 4-bit anti-aliasing requires no MSAA and emits a single textured quad per glyph.
 */

inline constexpr int kTerminusTextureW = 256;
inline constexpr int kTerminusTextureH = 212; // 8x18 (rows 0..119) + 6x12 (rows 128..211)

/// Unpacks both 4-bit Terminus strikes into a tightly packed 256x212 R8 buffer (54,272 bytes).
void unpackTerminusAtlasR8(uint8_t* dst256x212) noexcept;

/// Renders a single printable ASCII character inside a cell of size (w, h).
/// Returns true if character was rendered (cp in 32..126), false otherwise.
bool renderVectorFontGlyph(BatchRenderer2D& r, uint32_t cp,
                           float x, float y, float w, float h,
                           float red, float green, float blue, float alpha = 1.0f);

/// High-level string drawing routine using the bundled Terminus AA font.
void drawVectorText(BatchRenderer2D& r, float x, float y, float size,
                    std::string_view text,
                    float red, float green, float blue, float alpha = 1.0f);

inline void drawVectorText(BatchRenderer2D& r, std::string_view text, float x, float y, float size,
                           float red, float green, float blue, float alpha = 1.0f) {
    drawVectorText(r, x, y, size, text, red, green, blue, alpha);
}

inline void drawVectorText(BatchRenderer2D& r, float x, float y, float size,
                           std::string_view text, const Color& color) {
    drawVectorText(r, x, y, size, text, color.r, color.g, color.b, color.a);
}

inline void drawVectorText(BatchRenderer2D& r, std::string_view text, float x, float y, float size,
                           const Color& color) {
    drawVectorText(r, x, y, size, text, color.r, color.g, color.b, color.a);
}

/// Returns the advance width of a string rendered with drawVectorText.
[[nodiscard]] float getVectorTextWidth(float size, std::string_view text) noexcept;

} // namespace eatsbits::ui::glyph
