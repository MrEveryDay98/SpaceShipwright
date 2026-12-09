#pragma once

#include <functional>
#include <optional>
#include <string_view>
#include <vector>

#include <libultraship/libultra/types.h>

#include <ship/utils/color.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusAbilities.h"

struct PlayState;
union Vtx;

inline constexpr u16 SAMUS_PAUSE_STATE_SETUP = 3;
inline constexpr u16 SAMUS_PAUSE_STATE_MAIN = 6;
inline constexpr u16 SAMUS_PAUSE_EQUIP_ANIMATING = 3;
// The panel and grid colors are exact in RGBA5551, so the pause preview image can be filled to match them.
inline constexpr Color_RGBA8 SAMUS_PAUSE_PANEL_COLOR = { 8, 24, 16, 255 };
inline constexpr Color_RGBA8 SAMUS_PAUSE_GRID_COLOR = { 8, 49, 41, 255 };
inline constexpr f32 SAMUS_PAUSE_GRID_STEP = 16.0f;
inline constexpr Color_RGBA8 SAMUS_PAUSE_SOCKET_COLOR = { 15, 110, 86, 255 };
inline constexpr Color_RGBA8 SAMUS_PAUSE_AMBER_COLOR = { 239, 159, 39, 255 };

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
[[nodiscard]] s16 SamusPauseUi_LabelWidth(std::string_view text);
// Half-size font characters centered on centerX, in page units.
void SamusPauseUi_DrawLabel(PlayState* play, std::string_view text, s16 centerX, s16 top, u8 r, u8 g, u8 b);
void SamusPauseUi_DrawIcon(PlayState* play, Vtx* vtx, const char* texture, bool greyed);
// A square texture quad at a page position (y up, before offsetY), for icons off the vanilla vertex grids.
[[nodiscard]] Vtx* SamusPauseUi_IconQuad(PlayState* play, f32 left, f32 top, f32 size, s16 texels = 32);

struct SamusPausePoint {
    f32 x;
    f32 y;
};

// Flat-colored quads in page units (y up, before the page's offsetY), batched under the loaded matrix. Without
// pageSpace the page's offsetY isn't added, for the info panel's screen-space matrix.
class SamusPauseCanvas {
  public:
    explicit SamusPauseCanvas(PlayState* play, bool pageSpace = true);

    // Corners in the vanilla order (top left, top right, bottom left, bottom right); flipped to face the camera.
    void Quad(SamusPausePoint tl, SamusPausePoint tr, SamusPausePoint bl, SamusPausePoint br, Color_RGBA8 color);
    void Rect(f32 left, f32 top, f32 right, f32 bottom, Color_RGBA8 color);
    void Triangle(SamusPausePoint a, SamusPausePoint b, SamusPausePoint c, Color_RGBA8 color);
    void Line(SamusPausePoint a, SamusPausePoint b, f32 width, Color_RGBA8 color);
    void Outline(const SamusPausePoint* points, size_t count, f32 width, Color_RGBA8 color);
    void Ring(SamusPausePoint center, f32 radius, f32 width, s32 segments, Color_RGBA8 color);
    void Flush();

  private:
    PlayState* mPlay;
    bool mPageSpace;
    std::vector<Vtx> mVertices;
};

// No vanilla icon fits the Power Beam, so it is a ring around a core in the beam's color.
void SamusPauseUi_AddBeamIcon(SamusPauseCanvas& canvas, SamusPausePoint center, f32 scale, Color_RGBA8 core);
// The shot color the sword power gives the Power Beam.
[[nodiscard]] Color_RGBA8 SamusPauseUi_SwordPowerColor(SamusSwordPower power);
// The Power Beam takes the sword power's color.
[[nodiscard]] Color_RGBA8 SamusPauseUi_BeamColor(SamusBeamKind beam);
// An amber plate with pointed ends.
void SamusPauseUi_AddPlate(SamusPauseCanvas& canvas, f32 left, f32 top, f32 right, f32 bottom);
// The selected entry's name on a plate across the bottom edge of the page.
void SamusPauseUi_DrawNamePlate(PlayState* play, std::string_view text);
// A square outline with its top left corner at (left, top).
void SamusPauseUi_AddSquare(SamusPauseCanvas& canvas, f32 left, f32 top, f32 size, f32 width, Color_RGBA8 color);
// Pulsing amber corner brackets around a cell.
void SamusPauseUi_DrawCursor(PlayState* play, f32 left, f32 top, f32 size);
// Moves to the nearest selectable entry in the pressed direction; off the side of the page goes to the page arrows.
void SamusPauseUi_MoveCursor(PlayState* play, const SamusPauseDirections& directions, size_t count,
                             const std::function<std::optional<SamusPausePoint>(size_t)>& selectableCenter,
                             size_t& cursor);
