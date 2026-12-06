#pragma once

struct PlayState;

// Changes health by the exact amount, without the random damage variance.
void SamusDamage_ChangeHealthExactly(PlayState* play, short healthChange);
