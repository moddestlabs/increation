#ifndef INCREATION_GEO_TYPES_HPP
#define INCREATION_GEO_TYPES_HPP

#include <cstdint>
#include <cmath>
#include <string>

namespace increation {

/**
 * Signed astronomical/historical year:
 *   Negative values represent BCE (e.g., -753 = 753 BCE, -218 = 218 BCE).
 *   Positive values represent CE  (e.g.,  117 = 117 CE,  1492 = 1492 CE).
 */
using HistoricalYear = int32_t;

struct Vec2f {
    float x{0.0f};
    float y{0.0f};

    constexpr Vec2f operator+(Vec2f o) const noexcept { return {x + o.x, y + o.y}; }
    constexpr Vec2f operator-(Vec2f o) const noexcept { return {x - o.x, y - o.y}; }
    constexpr Vec2f operator*(float s) const noexcept { return {x * s, y * s}; }
};

struct LatLon {
    double latDeg{0.0}; // [-90.0, +90.0] (North positive)
    double lonDeg{0.0}; // [-180.0, +180.0] (East positive)
};

struct GeoBounds {
    double minLatDeg{-90.0};
    double maxLatDeg{90.0};
    double minLonDeg{-180.0};
    double maxLonDeg{180.0};
    bool wrapLongitude{true}; // True for full-globe circumnavigation
};

/**
 * Matches Eatscharted's BiomeId enum so EarthAtlas samples feed directly
 * into the Living Cartography WGSL parchment & watercolor shader.
 */
enum class BiomeId : uint8_t {
    OceanDeep          = 0,
    CoastalShoals      = 1,
    SandyBeach         = 2,
    SaltMarsh          = 3,
    LushMeadow         = 4,
    DeciduousWoodland  = 5,
    TaigaPines         = 6,
    AridSteppe         = 7,
    BadlandsCanyon     = 8,
    AlpinePeak         = 9,
    CalamityBlight     = 10, // Volcanic ash (Pompeii), plague/war devastation
    DungeonFlagstone   = 11,
    DungeonHatchedWall = 12,
    SnowyTundra        = 13,
    GlacialIce         = 14
};

/**
 * Combinatorial architectural & banner style kits synthesized by InkCanvas.
 * Avoids authoring bespoke art for every city in history.
 */
enum class CultureStyle : uint8_t {
    None                  = 0,
    PrehistoricMegalith   = 1,
    MesopotamianMudbrick  = 2,
    EgyptianMonumental    = 3,
    GrecoRomanClassical   = 4,
    CelticNordicTimber    = 5,
    EastAsianPagoda       = 6,
    SouthAsianTemple      = 7,
    IslamicDome           = 8,
    MesoamericanPyramid   = 9,
    MedievalEuropeanStone = 10,
    EarlyModernColonial   = 11,
    IndustrialModern      = 12
};

enum class SettlementTier : uint8_t {
    Inactive   = 0, // Not yet founded or completely vanished
    Camp       = 1,
    Hamlet     = 2,
    Town       = 3,
    Citadel    = 4,
    Metropolis = 5,
    Ruins      = 6  // Abandoned/sacked site still visible as inked ruins
};

/**
 * Optional bespoke "Hero Wonder" standee IDs that visually anchor iconic locales.
 */
enum class WonderId : uint16_t {
    None            = 0,
    GreatPyramids   = 1,
    LighthouseAlex  = 2,
    Parthenon       = 3,
    Colosseum       = 4,
    HagiaSophia     = 5,
    GreatWall       = 6,
    Petra           = 7,
    AngkorWat       = 8,
    MachuPicchu     = 9,
    Stonehenge      = 10,
    SecondTemple    = 11,
    CothonCarthage  = 12,
    ZigguratOfUr    = 13,
    FirstTemple     = 14,
    IshtarGate      = 15,
    MountSinai      = 16,
    TempleOfArtemis = 17
};

/**
 * Maps geographic (lat, lon) coordinates to Eatscharted's 2.5D tabletop (x, z)
 * plane, supporting both full-Earth east-west wrapping and regional slices
 * (e.g., the Mediterranean vertical slice).
 */
struct MapProjection {
    GeoBounds bounds{};
    float worldWidth{4096.0f};  // Tabletop meters along X (West -> East)
    float worldHeight{2048.0f}; // Tabletop meters along Z (North -> South)

    [[nodiscard]] Vec2f latLonToWorld(LatLon geo) const noexcept;
    [[nodiscard]] LatLon worldToLatLon(Vec2f worldXZ) const noexcept;
    [[nodiscard]] float wrapWorldX(float x) const noexcept;
    [[nodiscard]] float wrappedDeltaX(float fromX, float toX) const noexcept;

    [[nodiscard]] static MapProjection makeFullEarth(float widthMeters = 8192.0f,
                                                     float heightMeters = 4096.0f) noexcept;
    [[nodiscard]] static MapProjection makeMediterraneanSlice(float widthMeters = 1024.0f,
                                                              float heightMeters = 512.0f) noexcept;
    [[nodiscard]] static MapProjection makeAncientNearEastSlice(float widthMeters = 1536.0f,
                                                                float heightMeters = 768.0f) noexcept;
};

} // namespace increation

#endif // INCREATION_GEO_TYPES_HPP
