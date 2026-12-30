#include "text/text_engine.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>

namespace increation {

namespace {
uint64_t makeGlyphKey(FontId fontId, uint32_t pixelSize, uint32_t glyphIndex) {
    return (static_cast<uint64_t>(fontId & 0xFFFFu) << 48) |
           (static_cast<uint64_t>(pixelSize & 0xFFFFu) << 32) |
           static_cast<uint64_t>(glyphIndex);
}
} // namespace

TextEngine::~TextEngine() {
    shutdown();
}

bool TextEngine::initialize(uint32_t atlasSize) {
    if (FT_Init_FreeType(&ftLib_) != 0) {
        std::cerr << "[Increation Text] FT_Init_FreeType failed.\n";
        return false;
    }
    hbBuffer_ = hb_buffer_create();
    if (!hbBuffer_) {
        std::cerr << "[Increation Text] hb_buffer_create failed.\n";
        return false;
    }

    atlasSize_ = std::max(512u, atlasSize);
    atlasPixels_.assign(static_cast<size_t>(atlasSize_) * static_cast<size_t>(atlasSize_), 0u);
    cursorX_ = 1;
    cursorY_ = 1;
    rowHeight_ = 0;
    atlasDirty_ = true;
    return true;
}

void TextEngine::shutdown() {
    for (auto& [id, entry] : fonts_) {
        if (entry.hbFont) hb_font_destroy(entry.hbFont);
        if (entry.ftFace) FT_Done_Face(entry.ftFace);
    }
    fonts_.clear();
    glyphCache_.clear();

    if (hbBuffer_) {
        hb_buffer_destroy(hbBuffer_);
        hbBuffer_ = nullptr;
    }
    if (ftLib_) {
        FT_Done_FreeType(ftLib_);
        ftLib_ = nullptr;
    }
}

FontId TextEngine::loadFont(const std::string& ttfPath) {
    if (!ftLib_) return kInvalidFontId;

    FT_Face face = nullptr;
    if (FT_New_Face(ftLib_, ttfPath.c_str(), 0, &face) != 0) {
        std::cerr << "[Increation Text] Failed to load font: " << ttfPath << "\n";
        return kInvalidFontId;
    }

    FT_Set_Pixel_Sizes(face, 0, 32);
    hb_font_t* hbFont = hb_ft_font_create(face, nullptr);
    if (!hbFont) {
        FT_Done_Face(face);
        return kInvalidFontId;
    }

    const FontId id = nextFontId_++;
    fonts_[id] = FontEntry{face, hbFont, 32u};
    return id;
}

bool TextEngine::shape(FontId fontId, float fontSizePx, std::string_view utf8Text,
                       ShapedRun& outRun, float trackingEm) {
    outRun = {};
    if (!hbBuffer_ || utf8Text.empty() || fontSizePx <= 0.0f) return false;

    auto it = fonts_.find(fontId);
    if (it == fonts_.end()) return false;
    FontEntry& entry = it->second;

    const uint32_t pixelSize = static_cast<uint32_t>(std::max(1, static_cast<int>(std::lround(fontSizePx))));
    if (entry.currentPixelSize != pixelSize) {
        FT_Set_Pixel_Sizes(entry.ftFace, 0, pixelSize);
        hb_ft_font_changed(entry.hbFont);
        entry.currentPixelSize = pixelSize;
    }

    hb_buffer_reset(hbBuffer_);
    hb_buffer_add_utf8(hbBuffer_, utf8Text.data(), static_cast<int>(utf8Text.size()),
                       0, static_cast<int>(utf8Text.size()));
    // Automatically detect Latin, Greek, Hebrew (RTL), etc.
    hb_buffer_guess_segment_properties(hbBuffer_);

    hb_shape(entry.hbFont, hbBuffer_, nullptr, 0);

    unsigned int glyphCount = 0;
    const hb_glyph_info_t* infos = hb_buffer_get_glyph_infos(hbBuffer_, &glyphCount);
    const hb_glyph_position_t* positions = hb_buffer_get_glyph_positions(hbBuffer_, &glyphCount);

    outRun.fontId = fontId;
    outRun.fontSizePx = fontSizePx;
    outRun.isRtl = (hb_buffer_get_direction(hbBuffer_) == HB_DIRECTION_RTL);
    outRun.glyphs.reserve(glyphCount);

    const float trackingPx = trackingEm * fontSizePx;
    float totalW = 0.0f;
    for (unsigned int i = 0; i < glyphCount; ++i) {
        ShapedGlyph g;
        g.glyphIndex = infos[i].codepoint;
        g.cluster = infos[i].cluster;
        g.xAdvance = static_cast<float>(positions[i].x_advance) / 64.0f + ((i + 1 < glyphCount) ? trackingPx : 0.0f);
        g.yAdvance = static_cast<float>(positions[i].y_advance) / 64.0f;
        g.xOffset = static_cast<float>(positions[i].x_offset) / 64.0f;
        g.yOffset = static_cast<float>(positions[i].y_offset) / 64.0f;
        totalW += g.xAdvance;
        outRun.glyphs.push_back(g);
    }
    outRun.totalWidth = totalW;
    return true;
}

bool TextEngine::getOrRasterizeGlyph(FontId fontId, float fontSizePx, uint32_t glyphIndex, AtlasGlyph& outGlyph) {
    const uint32_t pixelSize = static_cast<uint32_t>(std::max(1, static_cast<int>(std::lround(fontSizePx))));
    const uint64_t key = makeGlyphKey(fontId, pixelSize, glyphIndex);

    auto cached = glyphCache_.find(key);
    if (cached != glyphCache_.end()) {
        outGlyph = cached->second;
        return true;
    }

    auto it = fonts_.find(fontId);
    if (it == fonts_.end()) return false;
    FontEntry& entry = it->second;

    if (entry.currentPixelSize != pixelSize) {
        FT_Set_Pixel_Sizes(entry.ftFace, 0, pixelSize);
        hb_ft_font_changed(entry.hbFont);
        entry.currentPixelSize = pixelSize;
    }

    if (FT_Load_Glyph(entry.ftFace, glyphIndex, FT_LOAD_DEFAULT) != 0) return false;
    if (FT_Render_Glyph(entry.ftFace->glyph, FT_RENDER_MODE_NORMAL) != 0) return false;

    const FT_Bitmap& bmp = entry.ftFace->glyph->bitmap;
    const uint32_t w = bmp.width;
    const uint32_t h = bmp.rows;

    if (cursorX_ + w + 2u >= atlasSize_) {
        cursorX_ = 1u;
        cursorY_ += rowHeight_ + 2u;
        rowHeight_ = 0u;
    }
    if (cursorY_ + h + 2u >= atlasSize_) {
        return false; // Atlas full
    }

    for (uint32_t row = 0; row < h; ++row) {
        const uint8_t* src = bmp.buffer + static_cast<size_t>(row) * static_cast<size_t>(std::abs(bmp.pitch));
        uint8_t* dst = atlasPixels_.data() + static_cast<size_t>(cursorY_ + row) * atlasSize_ + cursorX_;
        std::memcpy(dst, src, w);
    }

    AtlasGlyph ag;
    ag.atlasX = cursorX_;
    ag.atlasY = cursorY_;
    ag.width = w;
    ag.height = h;
    ag.bearingX = entry.ftFace->glyph->bitmap_left;
    ag.bearingY = entry.ftFace->glyph->bitmap_top;

    cursorX_ += w + 2u;
    rowHeight_ = std::max(rowHeight_, h);
    atlasDirty_ = true;

    glyphCache_[key] = ag;
    outGlyph = ag;
    return true;
}

} // namespace increation
