#pragma once

#include <cstdint>
#include <string>
#include <vector>

// An enemy with its own Speed, Attack Speed, Turn Speed, Notice Range, Health and Damage settings; other enemies use
// the global fallback ones.
struct EnemyTuningEntry {
    int16_t actorId;
    // Used in the CVar names, so it must never change once shipped.
    const char* key;
    const char* displayName;
    // The damage of the enemy's main attack, which Base Damage starts at; its other attacks scale with it.
    int32_t defaultDamage;
    std::string speedCvarName;
    std::string attackSpeedCvarName;
    std::string damageCvarName;
    std::string baseDamageCvarName;
    std::string turnSpeedCvarName;
    std::string noticeRangeCvarName;
    std::string healthCvarName;
};

const std::vector<EnemyTuningEntry>& GetEnemyTuningTable();

// nullptr for an enemy that uses the global fallback settings.
const EnemyTuningEntry* FindEnemyTuningEntry(int16_t actorId);

void ResetEnemyTuningToDefaults();
