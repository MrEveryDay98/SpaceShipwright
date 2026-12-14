#pragma once

#include <libultraship/libultra/types.h>

extern "C" {
#include "z64math.h"
}

struct PlayState;

enum class SamusEnemyBlastKind : s16 { Armos, Dodongo, BabyDodongo };

// A death blast with a visible shell that hurts everything it reaches, sized and weighted per enemy.
void SamusEnemyBlast_Spawn(PlayState* play, const Vec3f& pos, SamusEnemyBlastKind kind);
