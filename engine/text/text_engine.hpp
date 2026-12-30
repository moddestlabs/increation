#pragma once

#include <ft2build.h>
#include FT_FREETYPE_H
#include <hb.h>
#include <hb-ft.h>

#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace increation {

using FontId = uint32_t;
constexpr FontId kInvalidFontId = 0;

struct ShapedGlyph {
    uint32_t glyphIndex = 0;
    uint32_t cluster = 0;
    float xAdvance = 0.0f;
    float yAdvance = 0.0f;
    float xOffset = 0.0f;
    float yOffset = 0.0f;
};

struct ShapedRun {
    FontId fontId = kInvalidFontId;
    float fontSizePx = 0.0f;
    float totalWidth = 0.0f;
    bool isRtl = false;
    std::vector<ShapedGlyph> glyphs;
};

struct AtlasGlyph {
    uint32_t atlasX = 0;
    uint32_t atlasY = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    int32_t bearingX = 0;
    int32_t bearingY = 0;
};

class TextEngine {
public:
    TextEngine() = default;
    ~TextEngine();

    TextEngine(const TextEngine&) = delete;
    TextEngine& operator=(const TextEngine&) = delete;

    bool initialize(uint32_t atlasSize = 2048);
    void shutdown();

    FontId loadFont(const std::string& ttfPath);

    // Shapes UTF-8 text via HarfBuzz with automatic script & direction detection (Latin, Greek, Hebrew/RTL).
    // trackingEm adds extra letter-spacing in em units (e.g., 0.30f for wide map region labels).
    bool shape(FontId fontId, float fontSizePx, std::string_view utf8Text,
               ShapedRun& outRun, float trackingEm = 0.0f);

    // Rasterizes & caches a glyph into the R8 glyph atlas.
    bool getOrRasterizeGlyph(FontId fontId, float fontSizePx, uint32_t glyphIndex, AtlasGlyph& outGlyph);

    const std::vector<uint8_t>& atlasPixels() const { return atlasPixels_; }
    uint32_t atlasSize() const { return atlasSize_; }
    bool atlasDirty() const { return atlasDirty_; }
    void clearAtlasDirty() { atlasDirty_ = false; }

private:
    struct FontEntry {
        FT_Face ftFace = nullptr;
        hb_font_t* hbFont = nullptr;
        uint32_t currentPixelSize = 0;
    };

    FT_Library ftLib_ = nullptr;
    hb_buffer_t* hbBuffer_ = nullptr;
    FontId nextFontId_ = 1;
    std::unordered_map<FontId, FontEntry> fonts_;

    uint32_t atlasSize_ = 2048;
    uint32_t cursorX_ = 1;
    uint32_t cursorY_ = 1;
    uint32_t rowHeight_ = 0;
    bool atlasDirty_ = false;
    std::vector<uint8_t> atlasPixels_;
    std::unordered_map<uint64_t, AtlasGlyph> glyphCache_;
};

} // namespace increation
