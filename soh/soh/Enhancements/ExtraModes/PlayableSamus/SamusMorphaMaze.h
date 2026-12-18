#pragma once

#include <libultraship/libultra/types.h>
#include <ship/utils/color.h>

extern "C" {
#include "z64math.h"
}

struct Actor;
struct BossMo;
struct PlayState;

// Morpha's finale: a standing tangle of tentacle tubes over the pool. The nucleus flees through them; a tube mouth on
// the walkway swallows the morph ball, which then rolls along the tubes like a rail. The nucleus lays eggs that blow
// the ball back out.
void MorphaMaze_Reset();
void MorphaMaze_Start(PlayState* play, BossMo& core);
// Removes the tubes and eggs and lets the ball go.
void MorphaMaze_End();
// Moves the maze one frame, after the nucleus's own update; `nucleus` is where the nucleus is held.
void MorphaMaze_Update(PlayState* play, BossMo& core, Vec3f& nucleus);
[[nodiscard]] bool MorphaMaze_IsTube(const Actor* actor);
void MorphaMaze_Forget(const Actor* actor);
[[nodiscard]] bool MorphaMaze_IsGrowing();
[[nodiscard]] bool MorphaMaze_HoldsBall();
// Out of the water, where bombs can reach it.
[[nodiscard]] bool MorphaMaze_NucleusInTubes();
// Cornered by the ball when hit, the nucleus flees through the deep water to another tube.
void MorphaMaze_OnNucleusHit();
// A translucent shell around the nucleus, as its membrane is drawn, in one color.
void MorphaMaze_DrawShell(PlayState* play, const BossMo& core, const Color_RGB8& color, u8 alpha);
// The nucleus's red shell and its eggs, drawn after the nucleus.
void MorphaMaze_Draw(PlayState* play, const BossMo& core);
