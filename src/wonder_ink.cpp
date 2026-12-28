#include "increation/wonder_ink.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace increation {

namespace {

struct RGBA {
    uint8_t r, g, b, a;
};

struct TilePainter {
    eatscharted::InkAtlasData& atlas;
    uint16_t layer;
    uint32_t w;
    uint32_t h;
    std::vector<float> heightMap;
    std::vector<uint8_t> emissiveMap;

    TilePainter(eatscharted::InkAtlasData& a, uint16_t lyr)
        : atlas(a), layer(lyr), w(a.width), h(a.height),
          heightMap(static_cast<size_t>(a.width) * a.height, 0.0f),
          emissiveMap(static_cast<size_t>(a.width) * a.height, 0u) {
        clear();
    }

    size_t pixelOffset(uint32_t x, uint32_t y) const noexcept {
        return (static_cast<size_t>(layer) * w * h + static_cast<size_t>(y) * w + x) * 4u;
    }

    void clear() {
        const size_t base = static_cast<size_t>(layer) * w * h * 4u;
        const size_t bytes = static_cast<size_t>(w) * h * 4u;
        if (base + bytes <= atlas.albedoBytes.size()) {
            std::memset(atlas.albedoBytes.data() + base, 0, bytes);
        }
        if (base + bytes <= atlas.normalBytes.size()) {
            std::memset(atlas.normalBytes.data() + base, 0, bytes);
        }
        std::fill(heightMap.begin(), heightMap.end(), 0.0f);
        std::fill(emissiveMap.begin(), emissiveMap.end(), 0u);
    }

    void setPixel(int x, int y, RGBA c, float height = 0.5f, uint8_t emissive = 0u) noexcept {
        if (x < 0 || y < 0 || x >= static_cast<int>(w) || y >= static_cast<int>(h)) return;
        const size_t off = pixelOffset(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
        if (off + 3 >= atlas.albedoBytes.size()) return;
        atlas.albedoBytes[off + 0] = c.r;
        atlas.albedoBytes[off + 1] = c.g;
        atlas.albedoBytes[off + 2] = c.b;
        atlas.albedoBytes[off + 3] = c.a;
        heightMap[static_cast<size_t>(y) * w + static_cast<uint32_t>(x)] = height;
        emissiveMap[static_cast<size_t>(y) * w + static_cast<uint32_t>(x)] = emissive;
    }

    bool isOpaque(int x, int y) const noexcept {
        if (x < 0 || y < 0 || x >= static_cast<int>(w) || y >= static_cast<int>(h)) return false;
        const size_t off = pixelOffset(static_cast<uint32_t>(x), static_cast<uint32_t>(y));
        return atlas.albedoBytes[off + 3] > 200u;
    }

    void fillRect(int x0, int y0, int x1, int y1, RGBA c, float height = 0.5f, uint8_t emissive = 0u) noexcept {
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                setPixel(x, y, c, height, emissive);
            }
        }
    }

    void fillCircle(float cx, float cy, float r, RGBA c, float height = 0.7f, uint8_t emissive = 0u) noexcept {
        const int x0 = static_cast<int>(std::floor(cx - r));
        const int x1 = static_cast<int>(std::ceil(cx + r));
        const int y0 = static_cast<int>(std::floor(cy - r));
        const int y1 = static_cast<int>(std::ceil(cy + r));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) {
                const float dx = static_cast<float>(x) - cx;
                const float dy = static_cast<float>(y) - cy;
                const float d2 = dx * dx + dy * dy;
                if (d2 <= r * r) {
                    const float z = std::sqrt(std::max(0.0f, 1.0f - d2 / (r * r + 1e-4f)));
                    setPixel(x, y, c, height * (0.6f + 0.4f * z), emissive);
                }
            }
        }
    }

    void fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, RGBA c, float height = 0.6f) noexcept {
        const int minX = std::max(0, static_cast<int>(std::floor(std::min({x0, x1, x2}))));
        const int maxX = std::min(static_cast<int>(w) - 1, static_cast<int>(std::ceil(std::max({x0, x1, x2}))));
        const int minY = std::max(0, static_cast<int>(std::floor(std::min({y0, y1, y2}))));
        const int maxY = std::min(static_cast<int>(h) - 1, static_cast<int>(std::ceil(std::max({y0, y1, y2}))));

        auto edge = [](float ax, float ay, float bx, float by, float px, float py) noexcept {
            return (px - ax) * (by - ay) - (py - ay) * (bx - ax);
        };
        const float area = edge(x0, y0, x1, y1, x2, y2);
        if (std::abs(area) < 1e-4f) return;

        for (int y = minY; y <= maxY; ++y) {
            for (int x = minX; x <= maxX; ++x) {
                const float px = static_cast<float>(x) + 0.5f;
                const float py = static_cast<float>(y) + 0.5f;
                const float w0 = edge(x1, y1, x2, y2, px, py);
                const float w1 = edge(x2, y2, x0, y0, px, py);
                const float w2 = edge(x0, y0, x1, y1, px, py);
                if ((area > 0.0f && w0 >= 0.0f && w1 >= 0.0f && w2 >= 0.0f) ||
                    (area < 0.0f && w0 <= 0.0f && w1 <= 0.0f && w2 <= 0.0f)) {
                    setPixel(x, y, c, height);
                }
            }
        }
    }

    // Adds crisp sepia India-ink outer silhouette + computes 2.5D normal map from heightMap
    void finalizeInkAndNormals() {
        constexpr RGBA kInk{38, 28, 22, 255};
        std::vector<std::pair<int, int>> outlinePts;
        for (int y = 1; y < static_cast<int>(h) - 1; ++y) {
            for (int x = 1; x < static_cast<int>(w) - 1; ++x) {
                if (isOpaque(x, y)) continue;
                if (isOpaque(x - 1, y) || isOpaque(x + 1, y) || isOpaque(x, y - 1) || isOpaque(x, y + 1)) {
                    outlinePts.emplace_back(x, y);
                }
            }
        }
        for (const auto& [x, y] : outlinePts) {
            setPixel(x, y, kInk, 0.25f, 0u);
        }

        // Compute Sobel-style normals from heightMap
        for (uint32_t y = 0; y < h; ++y) {
            for (uint32_t x = 0; x < w; ++x) {
                const uint32_t xm = (x > 0) ? x - 1 : x;
                const uint32_t xp = (x + 1 < w) ? x + 1 : x;
                const uint32_t ym = (y > 0) ? y - 1 : y;
                const uint32_t yp = (y + 1 < h) ? y + 1 : y;

                const float dX = (heightMap[static_cast<size_t>(y) * w + xp] - heightMap[static_cast<size_t>(y) * w + xm]) * 2.2f;
                const float dY = (heightMap[static_cast<size_t>(yp) * w + x] - heightMap[static_cast<size_t>(ym) * w + x]) * 2.2f;
                float nx = -dX;
                float ny = -dY;
                float nz = 1.0f;
                const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (len > 1e-5f) { nx /= len; ny /= len; nz /= len; }

                const size_t off = pixelOffset(x, y);
                atlas.normalBytes[off + 0] = static_cast<uint8_t>(std::clamp((nx * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                atlas.normalBytes[off + 1] = static_cast<uint8_t>(std::clamp((ny * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                atlas.normalBytes[off + 2] = static_cast<uint8_t>(std::clamp((nz * 0.5f + 0.5f) * 255.0f, 0.0f, 255.0f));
                atlas.normalBytes[off + 3] = emissiveMap[static_cast<size_t>(y) * w + x];
            }
        }
    }
};

void paintColosseum(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::Colosseum);
    constexpr RGBA kStoneLight{232, 214, 182, 255};
    constexpr RGBA kStoneMid{206, 184, 148, 255};
    constexpr RGBA kStoneDark{165, 142, 110, 255};
    constexpr RGBA kArchVoid{56, 42, 32, 255};
    constexpr RGBA kCrimson{168, 44, 42, 255};
    constexpr RGBA kInk{42, 30, 22, 255};

    // Elliptical travertine amphitheater body (y=24..58)
    for (int y = 24; y <= 58; ++y) {
        const float ny = (static_cast<float>(y) - 41.0f) / 18.0f;
        const int halfW = static_cast<int>(24.0f - ny * ny * 2.5f);
        for (int x = 32 - halfW; x <= 32 + halfW; ++x) {
            const float nx = static_cast<float>(x - 32) / 24.0f;
            const RGBA col = (nx < -0.25f) ? kStoneLight : ((nx < 0.35f) ? kStoneMid : kStoneDark);
            const float h = 0.45f + 0.45f * std::sqrt(std::max(0.0f, 1.0f - nx * nx));
            p.setPixel(x, y, col, h);
        }
    }

    // Iconic crimson Roman velarium awning rim along top
    p.fillRect(10, 22, 54, 24, kCrimson, 0.72f);

    // Three tiers of arched colonnades
    for (int tier = 0; tier < 3; ++tier) {
        const int yTop = 27 + tier * 10;
        p.fillRect(8, yTop - 1, 56, yTop - 1, kInk, 0.65f);
        for (int a = 0; a < 7; ++a) {
            const int ax = 12 + a * 6;
            p.fillRect(ax, yTop + 2, ax + 3, yTop + 7, kArchVoid, 0.25f);
            p.setPixel(ax + 1, yTop + 1, kArchVoid, 0.25f);
            p.setPixel(ax + 2, yTop + 1, kArchVoid, 0.25f);
        }
    }
    p.fillRect(7, 57, 57, 59, kStoneDark, 0.4f);
    p.finalizeInkAndNormals();
}

void paintParthenon(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::Parthenon);
    constexpr RGBA kMarble{242, 236, 222, 255};
    constexpr RGBA kMarbleShade{208, 198, 178, 255};
    constexpr RGBA kAcropolis{154, 138, 114, 255};
    constexpr RGBA kShadow{64, 52, 42, 255};
    constexpr RGBA kGold{214, 174, 78, 255};

    // Acropolis rocky plinth
    p.fillTriangle(4, 59, 60, 59, 52, 48, kAcropolis, 0.35f);
    p.fillTriangle(4, 59, 12, 48, 52, 48, kAcropolis, 0.40f);
    p.fillRect(9, 46, 55, 49, kMarbleShade, 0.55f);

    // Inner cella shadow + 8 Doric marble columns
    p.fillRect(13, 28, 51, 45, kShadow, 0.30f);
    for (int i = 0; i < 8; ++i) {
        const int cx = 12 + i * 5 + (i >= 4 ? 2 : 0);
        p.fillRect(cx, 28, cx + 2, 45, kMarble, 0.85f);
        p.setPixel(cx + 2, 28, kMarbleShade, 0.65f);
    }

    // Entablature & classical triangular pediment
    p.fillRect(10, 24, 54, 27, kMarble, 0.80f);
    p.fillTriangle(8, 24, 56, 24, 32, 13, kMarble, 0.88f);
    p.fillTriangle(14, 23, 50, 23, 32, 16, kMarbleShade, 0.62f);
    // Gilded pediment sculpture accent
    p.fillCircle(32, 20, 2.2f, kGold, 0.90f);
    p.finalizeInkAndNormals();
}

void paintLighthouseAlex(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::LighthouseAlex);
    constexpr RGBA kStoneLight{236, 224, 196, 255};
    constexpr RGBA kStoneShade{188, 170, 140, 255};
    constexpr RGBA kBronze{138, 108, 66, 255};
    constexpr RGBA kFireCore{255, 242, 150, 255};
    constexpr RGBA kFireOuter{255, 148, 38, 255};

    // Base pier & 3-tiered Pharos tower
    p.fillRect(14, 54, 50, 59, kStoneShade, 0.45f);
    p.fillRect(20, 38, 44, 54, kStoneLight, 0.75f);
    p.fillRect(35, 38, 44, 54, kStoneShade, 0.60f);

    // Octagonal middle tier
    p.fillRect(23, 24, 41, 37, kStoneLight, 0.80f);
    p.fillRect(34, 24, 41, 37, kStoneShade, 0.65f);

    // Cylindrical lantern cupola
    p.fillRect(26, 15, 38, 23, kBronze, 0.65f);
    p.fillTriangle(25, 15, 39, 15, 32, 8, kBronze, 0.82f);

    // Blazing emissive beacon fire!
    p.fillCircle(32.0f, 18.0f, 5.2f, kFireOuter, 0.95f, 220u);
    p.fillCircle(32.0f, 18.0f, 2.8f, kFireCore, 1.0f, 255u);
    p.finalizeInkAndNormals();
}

void paintHagiaSophia(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::HagiaSophia);
    constexpr RGBA kPlaster{224, 188, 152, 255};
    constexpr RGBA kPlasterShade{186, 144, 110, 255};
    constexpr RGBA kDome{156, 166, 174, 255};
    constexpr RGBA kDomeLight{192, 200, 206, 255};
    constexpr RGBA kGold{232, 192, 72, 255};

    // Main basilica nave & buttresses
    p.fillRect(10, 38, 54, 58, kPlaster, 0.65f);
    p.fillRect(38, 38, 54, 58, kPlasterShade, 0.55f);

    // Flanking half-domes
    p.fillCircle(19.0f, 38.0f, 9.5f, kDome, 0.72f);
    p.fillCircle(45.0f, 38.0f, 9.5f, kDome, 0.72f);

    // Great central Byzantine dome
    p.fillCircle(32.0f, 30.0f, 14.0f, kDomeLight, 0.92f);
    p.fillRect(16, 31, 48, 39, kPlaster, 0.75f);

    // Arched clerestory windows
    for (int x = 19; x <= 43; x += 4) {
        p.fillRect(x, 33, x + 1, 36, RGBA{48, 36, 28, 255}, 0.30f);
    }

    // Golden finial atop dome
    p.fillRect(31, 10, 33, 16, kGold, 0.95f, 120u);
    p.fillRect(29, 12, 35, 13, kGold, 0.95f, 120u);
    p.finalizeInkAndNormals();
}

void paintGreatPyramids(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::GreatPyramids);
    constexpr RGBA kSandLight{240, 212, 142, 255};
    constexpr RGBA kSandShade{192, 156, 94, 255};
    constexpr RGBA kGoldCap{248, 224, 118, 255};

    // Background Menkaure / Khafre pyramids
    p.fillTriangle(4, 56, 26, 56, 15, 36, kSandLight, 0.55f);
    p.fillTriangle(15, 36, 26, 56, 19, 56, kSandShade, 0.45f);

    p.fillTriangle(36, 56, 60, 56, 48, 32, kSandLight, 0.62f);
    p.fillTriangle(48, 32, 60, 56, 51, 56, kSandShade, 0.50f);

    // Great Pyramid of Khufu in center foreground
    p.fillTriangle(12, 58, 52, 58, 32, 18, kSandLight, 0.92f);
    p.fillTriangle(32, 18, 52, 58, 36, 58, kSandShade, 0.72f);

    // Electrum gilded pyramidion cap
    p.fillTriangle(29, 24, 35, 24, 32, 18, kGoldCap, 0.98f);
    p.finalizeInkAndNormals();
}

void paintCothonCarthage(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::CothonCarthage);
    constexpr RGBA kSea{82, 148, 166, 255};
    constexpr RGBA kStone{214, 192, 154, 255};
    constexpr RGBA kStoneShade{172, 148, 114, 255};
    constexpr RGBA kRoof{146, 58, 92, 255}; // Tyrian purple Punic roof

    // Circular fortified naval basin
    p.fillCircle(32.0f, 38.0f, 22.0f, kStone, 0.60f);
    p.fillCircle(32.0f, 38.0f, 16.0f, kSea, 0.20f);
    // Harbor entrance channel at bottom
    p.fillRect(28, 50, 36, 60, kSea, 0.20f);
    // Central Admiral's Island & Punic pavilion
    p.fillCircle(32.0f, 38.0f, 7.5f, kStoneShade, 0.75f);
    p.fillTriangle(25, 36, 39, 36, 32, 24, kRoof, 0.92f);
    p.finalizeInkAndNormals();
}

void paintSecondTemple(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::SecondTemple);
    constexpr RGBA kLimestone{238, 228, 202, 255};
    constexpr RGBA kLimestoneShade{196, 180, 148, 255};
    constexpr RGBA kGold{238, 198, 76, 255};

    // Temple Mount retaining wall & courtyard
    p.fillRect(8, 44, 56, 58, kLimestoneShade, 0.55f);
    p.fillRect(12, 34, 52, 44, kLimestone, 0.70f);
    // Sanctuary facade with golden portal
    p.fillRect(20, 16, 44, 44, kLimestone, 0.88f);
    p.fillRect(36, 16, 44, 44, kLimestoneShade, 0.72f);
    p.fillRect(20, 15, 44, 18, kGold, 0.95f);
    p.fillRect(28, 26, 36, 42, kGold, 0.85f);
    p.fillRect(30, 30, 34, 42, RGBA{58, 42, 28, 255}, 0.35f);
    p.finalizeInkAndNormals();
}

void paintZigguratOfUr(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::ZigguratOfUr);
    constexpr RGBA kBrickLight{214, 174, 118, 255};
    constexpr RGBA kBrickShade{166, 126, 78, 255};
    constexpr RGBA kStair{192, 152, 98, 255};
    constexpr RGBA kLapis{46, 92, 148, 255};
    constexpr RGBA kDarkDoor{54, 38, 24, 255};

    // Three stepped mudbrick terraces
    p.fillRect(6, 44, 58, 58, kBrickLight, 0.58f);
    p.fillRect(42, 44, 58, 58, kBrickShade, 0.45f);
    p.fillRect(13, 32, 51, 44, kBrickLight, 0.72f);
    p.fillRect(39, 32, 51, 44, kBrickShade, 0.58f);
    p.fillRect(20, 22, 44, 32, kBrickLight, 0.85f);
    p.fillRect(36, 22, 44, 32, kBrickShade, 0.70f);
    // Summit sanctuary with lapis frieze
    p.fillRect(25, 13, 39, 22, kBrickLight, 0.94f);
    p.fillRect(25, 13, 39, 15, kLapis, 0.96f);
    p.fillRect(30, 17, 34, 22, kDarkDoor, 0.40f);
    // Grand central & flanking processional staircases
    p.fillRect(29, 28, 35, 58, kStair, 0.88f);
    for (int y = 32; y <= 56; y += 4) {
        p.fillRect(29, y, 35, y, kBrickShade, 0.78f);
    }
    p.finalizeInkAndNormals();
}

void paintFirstTemple(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::FirstTemple);
    constexpr RGBA kStone{234, 220, 188, 255};
    constexpr RGBA kStoneShade{188, 170, 134, 255};
    constexpr RGBA kBronze{184, 126, 54, 255};
    constexpr RGBA kGold{244, 206, 78, 255};
    constexpr RGBA kFlame{255, 186, 62, 255};
    constexpr RGBA kPortal{52, 36, 24, 255};

    // Raised Temple platform & steps
    p.fillRect(8, 48, 56, 58, kStoneShade, 0.54f);
    p.fillRect(12, 42, 52, 48, kStone, 0.66f);
    // Main limestone sanctuary & cedar/gold cornice
    p.fillRect(16, 18, 48, 42, kStone, 0.84f);
    p.fillRect(38, 18, 48, 42, kStoneShade, 0.68f);
    p.fillRect(15, 15, 49, 19, kGold, 0.96f);
    // Inner Holy Place doorway
    p.fillRect(28, 26, 36, 42, kPortal, 0.35f);
    // Twin bronze pillars Jachin & Boaz flanking the porch
    p.fillRect(23, 21, 26, 43, kBronze, 0.92f);
    p.fillRect(38, 21, 41, 43, kBronze, 0.92f);
    p.fillRect(22, 19, 27, 21, kGold, 0.96f);
    p.fillRect(37, 19, 42, 21, kGold, 0.96f);
    // Forecourt bronze altar with warm emissive ember
    p.fillRect(28, 48, 36, 54, kBronze, 0.78f);
    p.fillCircle(32.0f, 46.5f, 3.0f, kFlame, 0.95f, 220u);
    p.finalizeInkAndNormals();
}

void paintIshtarGate(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::IshtarGate);
    constexpr RGBA kLapis{38, 86, 156, 255};
    constexpr RGBA kLapisDark{24, 58, 114, 255};
    constexpr RGBA kGold{238, 196, 76, 255};
    constexpr RGBA kArchShadow{36, 28, 26, 255};
    constexpr RGBA kRoad{210, 188, 146, 255};

    // Processional Way apron
    p.fillRect(18, 52, 46, 58, kRoad, 0.45f);
    // Twin crenellated glazed-brick towers
    p.fillRect(10, 16, 26, 56, kLapis, 0.86f);
    p.fillRect(38, 16, 54, 56, kLapis, 0.86f);
    p.fillRect(46, 16, 54, 56, kLapisDark, 0.72f);
    // Central gate bridge
    p.fillRect(24, 22, 40, 54, kLapis, 0.80f);
    // Crenellations
    for (int x = 10; x <= 52; x += 4) {
        const int topY = (x >= 26 && x <= 36) ? 18 : 12;
        p.fillRect(x, topY, x + 2, topY + 4, kLapis, 0.92f);
    }
    // Golden glazed relief bands
    p.fillRect(10, 26, 54, 28, kGold, 0.90f);
    p.fillRect(10, 40, 24, 42, kGold, 0.90f);
    p.fillRect(40, 40, 54, 42, kGold, 0.90f);
    // Arched gateway opening
    p.fillRect(27, 36, 37, 54, kArchShadow, 0.25f);
    p.fillCircle(32.0f, 36.0f, 5.0f, kArchShadow, 0.25f);
    p.finalizeInkAndNormals();
}

void paintMountSinai(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::MountSinai);
    constexpr RGBA kGraniteLight{186, 128, 96, 255};
    constexpr RGBA kGraniteShade{124, 78, 58, 255};
    constexpr RGBA kCloud{242, 232, 206, 255};
    constexpr RGBA kGlory{255, 214, 102, 255};

    // Flanking desert granite crags
    p.fillTriangle(4, 58, 28, 58, 16, 34, kGraniteLight, 0.62f);
    p.fillTriangle(16, 34, 28, 58, 20, 58, kGraniteShade, 0.48f);
    p.fillTriangle(36, 58, 60, 58, 48, 36, kGraniteLight, 0.60f);
    p.fillTriangle(48, 36, 60, 58, 52, 58, kGraniteShade, 0.48f);
    // Central Sinai massif peak
    p.fillTriangle(12, 58, 52, 58, 32, 20, kGraniteLight, 0.90f);
    p.fillTriangle(32, 20, 52, 58, 35, 58, kGraniteShade, 0.72f);
    // Radiant cloud & pillar of fire crowning the summit
    p.fillCircle(27.0f, 16.0f, 5.5f, kCloud, 0.92f, 110u);
    p.fillCircle(37.0f, 16.0f, 5.5f, kCloud, 0.92f, 110u);
    p.fillCircle(32.0f, 13.0f, 6.0f, kGlory, 0.98f, 235u);
    p.finalizeInkAndNormals();
}

void paintTempleOfArtemis(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::TempleOfArtemis);
    constexpr RGBA kMarble{244, 238, 224, 255};
    constexpr RGBA kMarbleShade{196, 186, 166, 255};
    constexpr RGBA kTerra{178, 86, 62, 255};
    constexpr RGBA kShadow{86, 74, 62, 255};

    // Wide stepped marble stylobate
    p.fillRect(5, 50, 59, 58, kMarbleShade, 0.56f);
    p.fillRect(8, 45, 56, 50, kMarble, 0.68f);
    // Deep recessed cella shadow
    p.fillRect(11, 24, 53, 45, kShadow, 0.42f);
    // Double-row Ionic peristyle columns
    for (int x = 11; x <= 51; x += 5) {
        p.fillRect(x, 24, x + 2, 45, kMarble, 0.88f);
        p.fillRect(x + 2, 24, x + 2, 45, kMarbleShade, 0.72f);
    }
    // Architrave & broad triangular pediment
    p.fillRect(8, 21, 56, 24, kMarble, 0.92f);
    p.fillTriangle(7, 21, 57, 21, 32, 10, kTerra, 0.94f);
    p.fillTriangle(12, 20, 52, 20, 32, 13, kMarble, 0.90f);
    p.finalizeInkAndNormals();
}

void paintStonehenge(eatscharted::InkAtlasData& atlas) {
    TilePainter p(atlas, WonderInkLayer::Stonehenge);
    constexpr RGBA kSarsen{182, 178, 166, 255};
    constexpr RGBA kSarsenShade{128, 124, 114, 255};
    constexpr RGBA kMoss{106, 134, 88, 255};

    // Turf earthwork henge mound
    p.fillRect(6, 52, 58, 58, kMoss, 0.40f);
    // Outer trilithon uprights (left & right)
    p.fillRect(10, 26, 16, 54, kSarsen, 0.72f);
    p.fillRect(15, 26, 17, 54, kSarsenShade, 0.58f);
    p.fillRect(21, 28, 26, 54, kSarsen, 0.72f);
    p.fillRect(10, 21, 27, 26, kSarsen, 0.80f); // Left lintel

    p.fillRect(38, 28, 43, 54, kSarsen, 0.72f);
    p.fillRect(48, 26, 54, 54, kSarsen, 0.72f);
    p.fillRect(53, 26, 55, 54, kSarsenShade, 0.58f);
    p.fillRect(37, 21, 54, 26, kSarsen, 0.80f); // Right lintel

    // Central tall solstice trilithon
    p.fillRect(25, 18, 30, 54, kSarsen, 0.90f);
    p.fillRect(34, 18, 39, 54, kSarsen, 0.90f);
    p.fillRect(38, 18, 40, 54, kSarsenShade, 0.76f);
    p.fillRect(23, 13, 41, 18, kSarsen, 0.95f); // Central lintel
    p.finalizeInkAndNormals();
}

} // namespace

void paintHistoricalWonderAtlas(eatscharted::InkAtlasData& atlas) {
    if (atlas.albedoBytes.empty() || atlas.normalBytes.empty()) {
        return;
    }
    paintColosseum(atlas);
    paintParthenon(atlas);
    paintLighthouseAlex(atlas);
    paintHagiaSophia(atlas);
    paintGreatPyramids(atlas);
    paintCothonCarthage(atlas);
    paintSecondTemple(atlas);
    paintZigguratOfUr(atlas);
    paintFirstTemple(atlas);
    paintIshtarGate(atlas);
    paintMountSinai(atlas);
    paintTempleOfArtemis(atlas);
    paintStonehenge(atlas);
}

uint16_t wonderInkLayerFor(WonderId wonder) noexcept {
    switch (wonder) {
        case WonderId::Colosseum:       return WonderInkLayer::Colosseum;
        case WonderId::Parthenon:       return WonderInkLayer::Parthenon;
        case WonderId::LighthouseAlex:  return WonderInkLayer::LighthouseAlex;
        case WonderId::HagiaSophia:     return WonderInkLayer::HagiaSophia;
        case WonderId::GreatPyramids:   return WonderInkLayer::GreatPyramids;
        case WonderId::CothonCarthage:  return WonderInkLayer::CothonCarthage;
        case WonderId::SecondTemple:    return WonderInkLayer::SecondTemple;
        case WonderId::ZigguratOfUr:    return WonderInkLayer::ZigguratOfUr;
        case WonderId::FirstTemple:     return WonderInkLayer::FirstTemple;
        case WonderId::IshtarGate:      return WonderInkLayer::IshtarGate;
        case WonderId::MountSinai:      return WonderInkLayer::MountSinai;
        case WonderId::TempleOfArtemis: return WonderInkLayer::TempleOfArtemis;
        case WonderId::Stonehenge:      return WonderInkLayer::Stonehenge;
        default:                        return 0u;
    }
}

} // namespace increation
