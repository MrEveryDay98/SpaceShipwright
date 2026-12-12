#include "EnemyTuningTable.h"

#include "soh/cvar_prefixes.h"

extern "C" {
#include "functions.h"
#include "macros.h"
}

static void AddEntry(std::vector<EnemyTuningEntry>& table, int16_t actorId, const char* key, const char* displayName,
                     int32_t defaultDamage) {
    const std::string base = std::string(CVAR_PREFIX_ENHANCEMENT) + ".EnemyTuning." + key;
    table.push_back({ actorId, key, displayName, defaultDamage, base + ".Speed", base + ".AttackSpeed",
                      base + ".Damage", base + ".BaseDamage", base + ".TurnSpeed", base + ".NoticeRange",
                      base + ".Health" });
}

// Alphabetical by display name, the order the menu lists them in. Enemies marked "contact only" hurt with a projectile
// actor or a grab; their damage settings only scale Playable Samus's contact damage (8).
const std::vector<EnemyTuningEntry>& GetEnemyTuningTable() {
    static const std::vector<EnemyTuningEntry> table = [] {
        std::vector<EnemyTuningEntry> t;
        AddEntry(t, ACTOR_EN_ANUBICE_FIRE, "EnAnubiceFire", "Anubis Fire Attack", 4);
        AddEntry(t, ACTOR_EN_AM, "EnAm", "Armos Statue", 8);
        AddEntry(t, ACTOR_EN_DODOJR, "EnDodojr", "Baby Dodongo", 8);
        AddEntry(t, ACTOR_EN_VALI, "EnVali", "Bari", 8);
        AddEntry(t, ACTOR_EN_VM, "EnVm", "Beamos", 16);
        AddEntry(t, ACTOR_EN_BIGOKUTA, "EnBigokuta", "Big Octo", 8);
        AddEntry(t, ACTOR_EN_PO_FIELD, "EnPoField", "Big/Small Poe Spawn Point", 4);
        AddEntry(t, ACTOR_EN_BILI, "EnBili", "Biri", 8);
        AddEntry(t, ACTOR_BG_HAKA_SGAMI, "BgHakaSgami", "Blade Trap", 4);
        AddEntry(t, ACTOR_EN_BB, "EnBb", "Bubble (Skull)", 8);
        AddEntry(t, ACTOR_EN_ATTACK_NIW, "EnAttackNiw", "Cucco (Attacking)", 16);
        AddEntry(t, ACTOR_EN_DH, "EnDh", "Dead Hand", 8);          // 8 grab / 4 arm swipe
        AddEntry(t, ACTOR_EN_DHA, "EnDha", "Dead Hand's Hand", 8); // Contact only
        AddEntry(t, ACTOR_EN_DEKUBABA, "EnDekubaba", "Deku Baba", 8);
        AddEntry(t, ACTOR_EN_DODONGO, "EnDodongo", "Dodongo", 16); // 16 fire breath / 8 tail swipe
        AddEntry(t, ACTOR_EN_TP, "EnTp", "Electric Tailpasaran", 8);
        AddEntry(t, ACTOR_EN_BX, "EnBx", "Electrified Tentacle (Jabu-Jabu's Belly)", 4);
        AddEntry(t, ACTOR_EN_FIRE_ROCK, "EnFireRock", "Falling Burning Rocks", 8); // Damage only
        AddEntry(t, ACTOR_EN_ENCOUNT2, "EnEncount2", "Falling Rock Spawner", 8);   // Contact damage only
        AddEntry(t, ACTOR_EN_FD, "EnFd", "Flare Dancer", 4);
        AddEntry(t, ACTOR_EN_FW, "EnFw", "Flare Dancer Core", 4);
        AddEntry(t, ACTOR_EN_FD_FIRE, "EnFdFire", "Flare Dancer Fire Attack", 8);
        AddEntry(t, ACTOR_EN_BROB, "EnBrob", "Flobbery Muscle Block (Jabu-Jabu's Belly)", 8);
        AddEntry(t, ACTOR_EN_FLOORMAS, "EnFloormas", "Floormaster", 16); // 16 grab / 8 hold tick
        AddEntry(t, ACTOR_EN_YUKABYUN, "EnYukabyun", "Flying Floor Tile", 4);
        AddEntry(t, ACTOR_EN_FZ, "EnFz", "Frezzard", 8); // 8 breath / 0 body touch (freeze only)
        AddEntry(t, ACTOR_EN_GELDB, "EnGeldb", "Gerudo Fighter", 8);
        AddEntry(t, ACTOR_EN_GOMA, "EnGoma", "Gohma Larva", 8);
        AddEntry(t, ACTOR_EN_SHOPNUTS, "EnShopnuts", "Grounded Sales Scrub", 8); // Contact only
        AddEntry(t, ACTOR_EN_CROW, "EnCrow", "Guay", 8);
        AddEntry(t, ACTOR_EN_HINTNUTS, "EnHintnuts", "Hint Deku Scrubs (Deku Tree)", 8); // Contact only
        AddEntry(t, ACTOR_EN_IK, "EnIk", "Iron Knuckle", 64);
        AddEntry(t, ACTOR_EN_FIREFLY, "EnFirefly", "Keese", 8);
        AddEntry(t, ACTOR_EN_BDFIRE, "EnBdfire", "King Dodongo's Fire Breath", 8);
        AddEntry(t, ACTOR_EN_RR, "EnRr", "Like-Like", 8);
        AddEntry(t, ACTOR_EN_ZF, "EnZf", "Lizalfos and Dinolfos", 8);
        AddEntry(t, ACTOR_EN_DEKUNUTS, "EnDekunuts", "Mad Scrub", 8); // Contact only
        AddEntry(t, ACTOR_EN_TRAP, "EnTrap", "Metal Spike Trap", 4);
        AddEntry(t, ACTOR_EN_MB, "EnMb", "Moblins", 8);
        AddEntry(t, ACTOR_EN_OKUTA, "EnOkuta", "Octorok", 8);
        AddEntry(t, ACTOR_EN_PEEHAT, "EnPeehat", "Peahat and Larva", 16);
        AddEntry(t, ACTOR_EN_POH, "EnPoh", "Poe", 8);
        AddEntry(t, ACTOR_EN_PO_SISTERS, "EnPoSisters", "Poe Sisters", 8);
        AddEntry(t, ACTOR_EN_RD, "EnRd", "Redead and Gibdo", 8);
        AddEntry(t, ACTOR_EN_BUBBLE, "EnBubble", "Shabom", 4);
        AddEntry(t, ACTOR_EN_SB, "EnSb", "Shell Blade", 8);
        AddEntry(t, ACTOR_EN_SKJ, "EnSkj", "Skullkid", 8);
        AddEntry(t, ACTOR_EN_SKJNEEDLE, "EnSkjneedle", "Skullkid Needle Attack", 8);
        AddEntry(t, ACTOR_EN_ST, "EnSt", "Skulltula", 4); // 4 drop/lunge / 8 body slam
        AddEntry(t, ACTOR_EN_NY, "EnNy", "Spike (Enemy)", 8);
        AddEntry(t, ACTOR_EN_SKB, "EnSkb", "Stalchild",
                 4); // Stalfos varies its attack damage between 16 (regular/down slash) and 32 (jump slash) in
        AddEntry(t, ACTOR_EN_TEST, "EnTest", "Stalfos", 16); // 16 slash / 32 jump slash
        AddEntry(t, ACTOR_EN_EIYER, "EnEiyer", "Stinger (Land)", 8);
        AddEntry(t, ACTOR_EN_WEIYER, "EnWeiyer", "Stinger (Water)", 8);
        AddEntry(t, ACTOR_EN_TITE, "EnTite", "Tektite", 8);
        AddEntry(t, ACTOR_EN_BA, "EnBa", "Tentacle (Inside Jabu-Jabu's Belly)", 4);
        AddEntry(t, ACTOR_EN_BW, "EnBw", "Torch Slug", 8);
        AddEntry(t, ACTOR_EN_WALLMAS, "EnWallmas", "Wallmaster", 8); // Contact only
        AddEntry(t, ACTOR_EN_KAREBABA, "EnKarebaba", "Withered Deku Baba",
                 8); // Regular Wolfos deals 4 (its static default); the White Wolfos variant (same actor,
        AddEntry(t, ACTOR_EN_WF, "EnWf", "Wolfos", 4); // 4 / 8 for White Wolfos
        return t;
    }();
    return table;
}

// Indexed by actor id, since the hooks look up every actor every frame.
const EnemyTuningEntry* FindEnemyTuningEntry(int16_t actorId) {
    static const std::vector<const EnemyTuningEntry*> byActorId = [] {
        std::vector<const EnemyTuningEntry*> index(ACTOR_ID_MAX, nullptr);
        for (const EnemyTuningEntry& entry : GetEnemyTuningTable()) {
            index[entry.actorId] = &entry;
        }
        return index;
    }();
    if ((actorId < 0) || (actorId >= ACTOR_ID_MAX)) {
        return nullptr;
    }
    return byActorId[actorId];
}
