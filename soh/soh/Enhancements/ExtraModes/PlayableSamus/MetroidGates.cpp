#include "soh/Enhancements/ExtraModes/PlayableSamus/MetroidGates.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <unordered_map>
#include <unordered_set>

#include "soh/Enhancements/randomizer/SeedContext.h"
#include "soh/Enhancements/randomizer/3drando/fill.hpp"
#include "soh/Enhancements/randomizer/entrance.h"
#include "soh/Enhancements/randomizer/location_access.h"
#include "soh/Enhancements/randomizer/rng.h"
#include "soh/SaveManager.h"
#include "soh/ShipInit.hpp"

#include <spdlog/spdlog.h>

namespace Rando {
void SetAllEntrancesData();
}

static constexpr const char* GATES_SAVE_SECTION = "playableSamusGates";
static constexpr std::array<f32, 4> GATED_SHARE = { 0.0f, 0.10f, 0.25f, 0.50f };
// The vanilla child and adult spawns, so the first places a seed starts in aren't sealed off.
static constexpr std::array<RandomizerRegion, 4> SPAWN_REGIONS = { RR_KF_LINKS_HOUSE, RR_KF_LINKS_PORCH,
                                                                   RR_TEMPLE_OF_TIME, RR_TOT_ENTRANCE };
static constexpr std::array<const char*, static_cast<size_t>(MetroidObstacle::Max)> OBSTACLE_NAMES = {
    "Red Chain", "Green Chain", "Brown Boulder", "Gray Boulder", "Bronze Boulder", "Black Obelisk",
};

static std::vector<MetroidGate> sGates;
static std::unordered_map<uint32_t, MetroidObstacle> sObstacleByEntrance;
static std::vector<bool> sBroken;

[[nodiscard]] static uint32_t EntranceKey(RandomizerRegion parent, RandomizerRegion connected) {
    return (static_cast<uint32_t>(parent) << 16) | static_cast<uint32_t>(connected);
}

static void RebuildLookup() {
    sObstacleByEntrance.clear();
    for (const MetroidGate& gate : sGates) {
        sObstacleByEntrance[EntranceKey(gate.parent, gate.connected)] = gate.obstacle;
        sObstacleByEntrance[EntranceKey(gate.reverseParent, gate.reverseConnected)] = gate.obstacle;
    }
}

void MetroidGates_Clear() {
    sGates.clear();
    sObstacleByEntrance.clear();
}

const std::vector<MetroidGate>& MetroidGates_Get() {
    return sGates;
}

[[nodiscard]] static std::vector<Rando::EntranceType> GatedTypes() {
    auto ctx = Rando::Context::GetInstance();
    std::vector<Rando::EntranceType> types;
    if (ctx->GetOption(RSK_METROID_GATE_BUILDINGS)) {
        types.insert(types.end(), { Rando::EntranceType::Interior, Rando::EntranceType::SpecialInterior,
                                    Rando::EntranceType::GrottoGrave });
    }
    if (ctx->GetOption(RSK_METROID_GATE_DUNGEONS)) {
        types.push_back(Rando::EntranceType::Dungeon);
    }
    return types;
}

[[nodiscard]] static bool TouchesSpawn(const Rando::Entrance& entrance) {
    return std::ranges::any_of(SPAWN_REGIONS, [&](RandomizerRegion region) {
        return (entrance.GetParentRegionKey() == region) || (entrance.GetOriginalConnectedRegionKey() == region);
    });
}

// Whether logic lets either age through with no items at all. A grotto that fails this is already sealed in vanilla, by
// a rock, a bomb wall or the Song of Storms, so it doesn't get an obstacle on top.
[[nodiscard]] static bool IsOpenWithNoItems(const Rando::Entrance& entrance) {
    const auto logic = Rando::Context::GetInstance()->GetLogic();
    logic->Reset();
    const RandomizerRegion previousRegion = logic->CurrentRegionKey;
    logic->CurrentRegionKey = entrance.GetParentRegionKey();
    const bool open = entrance.CheckConditionAtAgeTime(logic->IsChild, logic->AtDay, true) ||
                      entrance.CheckConditionAtAgeTime(logic->IsChild, logic->AtNight, true) ||
                      entrance.CheckConditionAtAgeTime(logic->IsAdult, logic->AtDay, true) ||
                      entrance.CheckConditionAtAgeTime(logic->IsAdult, logic->AtNight, true);
    logic->CurrentRegionKey = previousRegion;
    return open;
}

[[nodiscard]] static bool IsSealedGrotto(const Rando::Entrance& entrance) {
    return (entrance.GetType() == Rando::EntranceType::GrottoGrave) &&
           (!IsOpenWithNoItems(entrance) || !IsOpenWithNoItems(*entrance.GetReverse()));
}

// Whether a location in this seed's pool is past the doorway, in the regions reached from its far side without taking
// another doorway.
[[nodiscard]] static bool HasCheckBehind(const Rando::Entrance& entrance,
                                         const std::unordered_set<RandomizerCheck>& pool) {
    std::vector<RandomizerRegion> pending = { entrance.GetOriginalConnectedRegionKey() };
    std::unordered_set<RandomizerRegion> visited(pending.begin(), pending.end());
    while (!pending.empty()) {
        const Region* region = RegionTable(pending.back());
        pending.pop_back();
        if (std::ranges::any_of(region->locations, [&](const LocationAccess& location) {
                return pool.contains(location.GetLocation());
            })) {
            return true;
        }
        for (const Rando::Entrance& exit : region->exits) {
            const RandomizerRegion next = exit.GetOriginalConnectedRegionKey();
            if ((exit.GetType() == Rando::EntranceType::None) && visited.insert(next).second) {
                pending.push_back(next);
            }
        }
    }
    return false;
}

// The four kinds are equally likely; a boulder is one of its three types. Standing chains don't suit a grotto or grave
// hole, so those get a boulder or the obelisk.
[[nodiscard]] static MetroidObstacle RollObstacle(const Rando::Entrance& entrance) {
    const bool hole = (entrance.GetType() == Rando::EntranceType::GrottoGrave);
    switch (hole ? Random(2, 4) : Random(0, 4)) {
        case 0:
            return MetroidObstacle::RedChain;
        case 1:
            return MetroidObstacle::GreenChain;
        case 2:
            return static_cast<MetroidObstacle>(static_cast<uint32_t>(MetroidObstacle::BrownBoulder) + Random(0, 3));
        default:
            return MetroidObstacle::Obelisk;
    }
}

// How many locations logic reaches with every advancement item, from the current gates.
[[nodiscard]] static size_t ReachableLocations() {
    auto ctx = Rando::Context::GetInstance();
    ctx->GetLogic()->Reset();
    ValidateEntrances(false);
    return static_cast<size_t>(std::ranges::count_if(
        ctx->allLocations, [&](RandomizerCheck check) { return ctx->GetItemLocation(check)->IsAddedToPool(); }));
}

void MetroidGates_Assign() {
    MetroidGates_Clear();
    auto ctx = Rando::Context::GetInstance();
    const uint8_t density = ctx->GetOption(RSK_METROID_GATED_DOORWAYS).Get();
    if ((density == RO_METROID_GATES_OFF) || (density >= GATED_SHARE.size()) ||
        ctx->GetOption(RSK_NO_LOGIC).Is(RO_GENERIC_ON)) {
        return;
    }

    Rando::SetAllEntrancesData();
    const std::unordered_set<RandomizerCheck> pool(ctx->allLocations.begin(), ctx->allLocations.end());
    std::vector<Rando::Entrance*> candidates;
    for (const Rando::EntranceType type : GatedTypes()) {
        for (Rando::Entrance* entrance : GetShuffleableEntrances(type, true)) {
            if ((entrance->GetReverse() != nullptr) && !TouchesSpawn(*entrance) && !IsSealedGrotto(*entrance) &&
                HasCheckBehind(*entrance, pool)) {
                candidates.push_back(entrance);
            }
        }
    }
    if (candidates.empty()) {
        return;
    }

    Shuffle(candidates);
    const size_t count =
        std::max<size_t>(1, static_cast<size_t>(std::lround(candidates.size() * GATED_SHARE[density])));
    // A gate is kept only if logic still reaches every location it did without gates, so no age or area is cut off.
    const size_t reachable = ReachableLocations();
    for (const Rando::Entrance* entrance : candidates) {
        if (sGates.size() >= count) {
            break;
        }
        const Rando::Entrance& reverse = *entrance->GetReverse();
        sGates.push_back({ entrance->GetParentRegionKey(), entrance->GetOriginalConnectedRegionKey(),
                           reverse.GetParentRegionKey(), reverse.GetOriginalConnectedRegionKey(), entrance->GetIndex(),
                           reverse.GetIndex(), RollObstacle(*entrance) });
        RebuildLookup();
        if (ReachableLocations() < reachable) {
            sGates.pop_back();
        }
    }
    RebuildLookup();
    ctx->GetLogic()->Reset();
    SPDLOG_INFO("Metroid gates: {} of {} doorways ({} wanted)", sGates.size(), candidates.size(), count);
}

bool MetroidGates_ConditionMet(const Rando::Entrance& entrance) {
    if (sObstacleByEntrance.empty()) {
        return true;
    }
    const auto found =
        sObstacleByEntrance.find(EntranceKey(entrance.GetParentRegionKey(), entrance.GetOriginalConnectedRegionKey()));
    if (found == sObstacleByEntrance.end()) {
        return true;
    }
    switch (found->second) {
        case MetroidObstacle::RedChain:
            return logic->CanUse(RG_FAIRY_BOW);
        case MetroidObstacle::GreenChain:
        case MetroidObstacle::BronzeBoulder:
            return logic->CanUse(RG_MEGATON_HAMMER);
        case MetroidObstacle::BrownBoulder:
            return logic->CanUse(RG_BOMB_BAG);
        case MetroidObstacle::GrayBoulder:
            return logic->CanUse(RG_SILVER_GAUNTLETS);
        case MetroidObstacle::Obelisk:
            return logic->CanUse(RG_GOLDEN_GAUNTLETS);
        default:
            return true;
    }
}

void MetroidGates_WriteJson(nlohmann::ordered_json& json) {
    for (const MetroidGate& gate : sGates) {
        json["metroidGates"].push_back({
            { "doorway", RegionTable(gate.parent)->regionName + " <-> " + RegionTable(gate.connected)->regionName },
            { "obstacle", OBSTACLE_NAMES[static_cast<size_t>(gate.obstacle)] },
            { "regions",
              { static_cast<int32_t>(gate.parent), static_cast<int32_t>(gate.connected),
                static_cast<int32_t>(gate.reverseParent), static_cast<int32_t>(gate.reverseConnected) } },
            { "entrances", { gate.entrance, gate.reverseEntrance } },
        });
    }
}

void MetroidGates_ParseJson(const nlohmann::json& json) {
    MetroidGates_Clear();
    for (const nlohmann::json& entry : json.value("metroidGates", nlohmann::json::array())) {
        const auto name = std::ranges::find(OBSTACLE_NAMES, entry.value("obstacle", std::string()));
        const nlohmann::json regions = entry.value("regions", nlohmann::json::array());
        const nlohmann::json entrances = entry.value("entrances", nlohmann::json::array());
        if ((name == OBSTACLE_NAMES.end()) || (regions.size() != 4) || (entrances.size() != 2)) {
            continue;
        }
        sGates.push_back({ static_cast<RandomizerRegion>(regions[0].get<int32_t>()),
                           static_cast<RandomizerRegion>(regions[1].get<int32_t>()),
                           static_cast<RandomizerRegion>(regions[2].get<int32_t>()),
                           static_cast<RandomizerRegion>(regions[3].get<int32_t>()), entrances[0].get<int16_t>(),
                           entrances[1].get<int16_t>(),
                           static_cast<MetroidObstacle>(std::distance(OBSTACLE_NAMES.begin(), name)) });
    }
    RebuildLookup();
}

void MetroidGates_SaveRandomizer() {
    SaveManager::Instance->SaveData("metroidGateCount", static_cast<uint32_t>(sGates.size()));
    SaveManager::Instance->SaveArray("metroidGates", sGates.size(), [&](size_t i) {
        SaveManager::Instance->SaveStruct("", [&]() {
            const MetroidGate& gate = sGates[i];
            SaveManager::Instance->SaveData("parent", static_cast<int32_t>(gate.parent));
            SaveManager::Instance->SaveData("connected", static_cast<int32_t>(gate.connected));
            SaveManager::Instance->SaveData("reverseParent", static_cast<int32_t>(gate.reverseParent));
            SaveManager::Instance->SaveData("reverseConnected", static_cast<int32_t>(gate.reverseConnected));
            SaveManager::Instance->SaveData("entrance", gate.entrance);
            SaveManager::Instance->SaveData("reverseEntrance", gate.reverseEntrance);
            SaveManager::Instance->SaveData("obstacle", static_cast<uint8_t>(gate.obstacle));
        });
    });
}

void MetroidGates_LoadRandomizer() {
    MetroidGates_Clear();
    uint32_t count = 0;
    SaveManager::Instance->LoadData("metroidGateCount", count, 0u);
    sGates.resize(count);
    SaveManager::Instance->LoadArray("metroidGates", count, [&](size_t i) {
        SaveManager::Instance->LoadStruct("", [&]() {
            int32_t regions[4] = {};
            uint8_t obstacle = 0;
            SaveManager::Instance->LoadData("parent", regions[0]);
            SaveManager::Instance->LoadData("connected", regions[1]);
            SaveManager::Instance->LoadData("reverseParent", regions[2]);
            SaveManager::Instance->LoadData("reverseConnected", regions[3]);
            SaveManager::Instance->LoadData("entrance", sGates[i].entrance);
            SaveManager::Instance->LoadData("reverseEntrance", sGates[i].reverseEntrance);
            SaveManager::Instance->LoadData("obstacle", obstacle);
            sGates[i].parent = static_cast<RandomizerRegion>(regions[0]);
            sGates[i].connected = static_cast<RandomizerRegion>(regions[1]);
            sGates[i].reverseParent = static_cast<RandomizerRegion>(regions[2]);
            sGates[i].reverseConnected = static_cast<RandomizerRegion>(regions[3]);
            sGates[i].obstacle =
                static_cast<MetroidObstacle>(std::min<uint8_t>(obstacle, static_cast<uint8_t>(MetroidObstacle::Max)));
        });
    });
    std::erase_if(sGates, [](const MetroidGate& gate) { return gate.obstacle == MetroidObstacle::Max; });
    RebuildLookup();
}

std::optional<size_t> MetroidGates_FindByEntrance(int16_t entrance) {
    for (size_t i = 0; i < sGates.size(); i++) {
        if ((sGates[i].entrance == entrance) || (sGates[i].reverseEntrance == entrance)) {
            return i;
        }
    }
    return std::nullopt;
}

bool MetroidGates_IsBroken(size_t gate) {
    return (gate < sBroken.size()) && sBroken[gate];
}

void MetroidGates_SetBroken(size_t gate) {
    if (gate >= sBroken.size()) {
        sBroken.resize(gate + 1, false);
    }
    sBroken[gate] = true;
}

static void InitBroken(bool isDebug) {
    sBroken.clear();
}

static void LoadBroken() {
    sBroken.clear();
    uint32_t count = 0;
    SaveManager::Instance->LoadData("brokenCount", count, 0u);
    SaveManager::Instance->LoadArray("broken", count, [&](size_t i) {
        uint32_t gate = 0;
        SaveManager::Instance->LoadData("", gate);
        MetroidGates_SetBroken(gate);
    });
}

static void SaveBroken(const SaveContext& saveContext, int sectionID, bool fullSave) {
    std::vector<uint32_t> broken;
    for (uint32_t i = 0; i < sBroken.size(); i++) {
        if (sBroken[i]) {
            broken.push_back(i);
        }
    }
    SaveManager::Instance->SaveData("brokenCount", static_cast<uint32_t>(broken.size()));
    SaveManager::Instance->SaveArray("broken", broken.size(),
                                     [&](size_t i) { SaveManager::Instance->SaveData("", broken[i]); });
}

static void RegisterGatesSave() {
    static bool sRegistered = false;
    if (sRegistered) {
        return;
    }
    sRegistered = true;

    SaveManager::Instance->AddInitFunction(InitBroken);
    SaveManager::Instance->AddSaveFunction(GATES_SAVE_SECTION, 1, SaveBroken, true, SECTION_PARENT_NONE);
    SaveManager::Instance->AddLoadFunction(GATES_SAVE_SECTION, 1, LoadBroken);
}

static RegisterShipInitFunc initFunc(RegisterGatesSave);
