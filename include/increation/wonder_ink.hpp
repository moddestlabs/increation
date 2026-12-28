#ifndef INCREATION_WONDER_INK_HPP
#define INCREATION_WONDER_INK_HPP

#include "increation/geo_types.hpp"
#include "eatscharted/ink_canvas.hpp"
#include <cstdint>

namespace increation {

/**
 * Unused Eatscharted InkLayer slots repurposed by Increation for bespoke
 * hand-inked Historical Hero Wonder standees (64x64 RGBA8 albedo + normal/emissive).
 */
namespace WonderInkLayer {
    constexpr uint16_t Colosseum       = eatscharted::InkLayer::StandeeMonsterSlime;  // 28
    constexpr uint16_t Parthenon       = eatscharted::InkLayer::StandeeMonsterBandit; // 29
    constexpr uint16_t LighthouseAlex  = eatscharted::InkLayer::StandeeMonsterWyvern; // 30
    constexpr uint16_t HagiaSophia     = eatscharted::InkLayer::StandeeSlashArc;      // 31
    constexpr uint16_t GreatPyramids   = eatscharted::InkLayer::StandeeHeroCompanion; // 26
    constexpr uint16_t CothonCarthage  = eatscharted::InkLayer::StandeeDungeonArch;   // 19
    constexpr uint16_t SecondTemple    = eatscharted::InkLayer::StandeeStandingStone; // 21
    constexpr uint16_t ZigguratOfUr    = eatscharted::InkLayer::StandeeWindmill;      // 15
    constexpr uint16_t FirstTemple     = eatscharted::InkLayer::StandeeLighthouse;    // 16
    constexpr uint16_t IshtarGate      = eatscharted::InkLayer::StandeeMonastery;     // 17
    constexpr uint16_t MountSinai      = eatscharted::InkLayer::StandeeSignpost;      // 22
    constexpr uint16_t TempleOfArtemis = eatscharted::InkLayer::StandeeTreasureChest; // 23
    constexpr uint16_t Stonehenge      = eatscharted::InkLayer::StandeePortHarbor;    // 18
} // namespace WonderInkLayer

/**
 * Synthesizes hand-inked pen-and-watercolor Hero Wonder standees into the
 * Eatscharted InkAtlasData Texture2DArray before GPU upload.
 */
void paintHistoricalWonderAtlas(eatscharted::InkAtlasData& atlas);

/** Maps a WonderId to its bespoke InkLayer, or returns 0 if none. */
[[nodiscard]] uint16_t wonderInkLayerFor(WonderId wonder) noexcept;

} // namespace increation

#endif // INCREATION_WONDER_INK_HPP
