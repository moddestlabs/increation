#ifndef INCREATION_WONDER_INK_HPP
#define INCREATION_WONDER_INK_HPP

#include "increation/geo_types.hpp"
#include "encharted/ink_canvas.hpp"
#include <cstdint>

namespace increation {

/**
 * Unused Encharted InkLayer slots repurposed by Increation for bespoke
 * hand-inked Historical Hero Wonder standees (64x64 RGBA8 albedo + normal/emissive).
 */
namespace WonderInkLayer {
    constexpr uint16_t Colosseum       = encharted::InkLayer::StandeeMonsterSlime;  // 28
    constexpr uint16_t Parthenon       = encharted::InkLayer::StandeeMonsterBandit; // 29
    constexpr uint16_t LighthouseAlex  = encharted::InkLayer::StandeeMonsterWyvern; // 30
    constexpr uint16_t HagiaSophia     = encharted::InkLayer::StandeeSlashArc;      // 31
    constexpr uint16_t GreatPyramids   = encharted::InkLayer::StandeeHeroCompanion; // 26
    constexpr uint16_t CothonCarthage  = encharted::InkLayer::StandeeDungeonArch;   // 19
    constexpr uint16_t SecondTemple    = encharted::InkLayer::StandeeStandingStone; // 21
    constexpr uint16_t ZigguratOfUr    = encharted::InkLayer::StandeeWindmill;      // 15
    constexpr uint16_t FirstTemple     = encharted::InkLayer::StandeeLighthouse;    // 16
    constexpr uint16_t IshtarGate      = encharted::InkLayer::StandeeMonastery;     // 17
    constexpr uint16_t MountSinai      = encharted::InkLayer::StandeeSignpost;      // 22
    constexpr uint16_t TempleOfArtemis = encharted::InkLayer::StandeeTreasureChest; // 23
    constexpr uint16_t Stonehenge      = encharted::InkLayer::StandeePortHarbor;    // 18
} // namespace WonderInkLayer

/**
 * Synthesizes hand-inked pen-and-watercolor Hero Wonder standees into the
 * Encharted InkAtlasData Texture2DArray before GPU upload.
 */
void paintHistoricalWonderAtlas(encharted::InkAtlasData& atlas);

/** Maps a WonderId to its bespoke InkLayer, or returns 0 if none. */
[[nodiscard]] uint16_t wonderInkLayerFor(WonderId wonder) noexcept;

} // namespace increation

#endif // INCREATION_WONDER_INK_HPP
