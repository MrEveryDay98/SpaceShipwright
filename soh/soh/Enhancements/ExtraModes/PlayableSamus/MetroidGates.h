#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <nlohmann/json.hpp>

#include "soh/Enhancements/randomizer/randomizerTypes.h"

namespace Rando {
class Entrance;
}

// Metroid-gated doorways: a randomizer option that puts an obstacle needing one of Samus's abilities in a share of the
// doorways. Each gate belongs to a doorway pair, both sides of which need the ability in logic.
enum class MetroidObstacle : uint8_t {
    RedChain,
    GreenChain,
    BrownBoulder,
    GrayBoulder,
    BronzeBoulder,
    Obelisk,
    Max,
};

struct MetroidGate {
    RandomizerRegion parent;
    RandomizerRegion connected;
    RandomizerRegion reverseParent;
    RandomizerRegion reverseConnected;
    int16_t entrance;
    int16_t reverseEntrance;
    MetroidObstacle obstacle;
};

// Rolls the seed's gates; called for every seed generation attempt, before entrances are shuffled.
void MetroidGates_Assign();
void MetroidGates_Clear();
[[nodiscard]] const std::vector<MetroidGate>& MetroidGates_Get();
// Whether logic lets this entrance be taken past its gate, if it has one.
[[nodiscard]] bool MetroidGates_ConditionMet(const Rando::Entrance& entrance);

void MetroidGates_WriteJson(nlohmann::ordered_json& json);
void MetroidGates_ParseJson(const nlohmann::json& json);
void MetroidGates_SaveRandomizer();
void MetroidGates_LoadRandomizer();

// The gate on the doorway whose exit leads to this vanilla entrance, from either side.
[[nodiscard]] std::optional<size_t> MetroidGates_FindByEntrance(int16_t entrance);
[[nodiscard]] bool MetroidGates_IsBroken(size_t gate);
void MetroidGates_SetBroken(size_t gate);
