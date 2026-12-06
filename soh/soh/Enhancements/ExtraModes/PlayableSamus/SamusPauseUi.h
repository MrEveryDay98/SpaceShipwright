#pragma once

#include <functional>
#include <string_view>

#include <libultraship/libultra/types.h>

struct PlayState;
union Vtx;

inline constexpr u16 SAMUS_PAUSE_STATE_SETUP = 3;
inline constexpr u16 SAMUS_PAUSE_STATE_MAIN = 6;
inline constexpr u16 SAMUS_PAUSE_EQUIP_ANIMATING = 3;

struct SamusPauseDirections {
    bool left;
    bool right;
    bool up;
    bool down;
};

void SamusPauseUi_PlaySfx(u16 sfxId);
[[nodiscard]] SamusPauseDirections SamusPauseUi_ReadDirections(PlayState* play);
// Moves the cursor off a page arrow; true while it's on one, so the page ignores the input.
[[nodiscard]] bool SamusPauseUi_UpdatePageArrow(PlayState* play, const SamusPauseDirections& directions);
// Moves along the row (onto the page arrows past its ends) or to the nearest occupied cell in another row.
void SamusPauseUi_MoveInGrid(PlayState* play, const SamusPauseDirections& directions, s32 rows, s32 columns,
                             const std::function<bool(s32 row, s32 column)>& occupied, s32& row, s32& column);
// Half-size font characters centered on centerX, in page units.
void SamusPauseUi_DrawLabel(PlayState* play, std::string_view text, s16 centerX, s16 top, u8 r, u8 g, u8 b);
void SamusPauseUi_DrawIcon(PlayState* play, Vtx* vtx, const char* texture, bool greyed);
