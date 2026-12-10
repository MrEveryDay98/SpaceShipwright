#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <memory>
#include <vector>

#include <fast/resource/type/DisplayList.h>
#include <fast/resource/type/Texture.h>
#include <libultraship/bridge/consolevariablebridge.h>
#include <ship/Context.h>
#include <ship/resource/ResourceManager.h>

#include "soh/Enhancements/ExtraModes/PlayableSamus/PlayableSamus.h"
#include "soh/Enhancements/ExtraModes/PlayableSamus/SamusReflection.h"
#include "soh/Enhancements/game-interactor/GameInteractor.h"
#include "soh/ResourceManagerHelpers.h"
#include "soh/ShipInit.hpp"
#include "soh/frame_interpolation.h"

extern "C" {
#include "z64.h"
#include "variables.h"
#include "macros.h"
#include "functions.h"
#include "src/overlays/actors/ovl_En_Elf/z_en_elf.h"
extern PlayState* gPlayState;
}

// Ivan as exported is Navi's idle glow color (blue); other glow colors turn his hue by how far theirs is from it.
static constexpr f32 IVAN_BASE_HUE = 240.0f;
static constexpr f32 HUE_STEP = 5.0f;
static constexpr size_t HUE_STEPS = 72;
// Glows grayer than this (max minus min channel) have no hue to follow.
static constexpr f32 MIN_GLOW_CHROMA = 30.0f;

// Navi's usual scale is 0.008, where Ivan (about 150 units across in the export) is about 10 units across.
static constexpr f32 IVAN_SCALE_FACTOR = 8.0f;

// Navi is hidden in Link's hat while gone (unk_2A8 == 8 or fairy flag 8), and in first person when close to the view.
[[nodiscard]] static bool NaviIsShown(const EnElf& navi, PlayState* play) {
    const Player* player = GET_PLAYER(play);
    return (navi.unk_2A8 != 8) && !(navi.fairyFlags & 8) &&
           (!(player->stateFlags1 & PLAYER_STATE1_FIRST_PERSON) || (kREG(90) < navi.actor.projectedPos.z));
}

struct IvanBody {
    std::shared_ptr<Fast::DisplayList> source;
    std::vector<Gfx> instructions;
};

// His material with the texture and primitive color turned by one hue step.
struct IvanMaterial {
    std::vector<u8> texture;
    std::vector<Gfx> instructions;
};

// Turns a color's hue by `degrees`, keeping its brightness (the CSS hue-rotate matrix).
static void RotateHue(u8& r, u8& g, u8& b, f32 degrees) {
    const f32 c = cosf(degrees * static_cast<f32>(M_PI) / 180.0f);
    const f32 s = sinf(degrees * static_cast<f32>(M_PI) / 180.0f);
    const f32 in[3] = { static_cast<f32>(r), static_cast<f32>(g), static_cast<f32>(b) };
    const f32 m[3][3] = {
        { 0.213f + 0.787f * c - 0.213f * s, 0.715f - 0.715f * c - 0.715f * s, 0.072f - 0.072f * c + 0.928f * s },
        { 0.213f - 0.213f * c + 0.143f * s, 0.715f + 0.285f * c + 0.140f * s, 0.072f - 0.072f * c - 0.283f * s },
        { 0.213f - 0.213f * c - 0.787f * s, 0.715f - 0.715f * c + 0.715f * s, 0.072f + 0.928f * c + 0.072f * s },
    };
    u8* out[3] = { &r, &g, &b };
    for (s32 row = 0; row < 3; row++) {
        const f32 value = m[row][0] * in[0] + m[row][1] * in[1] + m[row][2] * in[2];
        *out[row] = static_cast<u8>(std::clamp(value, 0.0f, 255.0f));
    }
}

[[nodiscard]] static f32 Hue(f32 r, f32 g, f32 b) {
    const f32 max = std::max({ r, g, b });
    const f32 chroma = max - std::min({ r, g, b });
    f32 hue;
    if (max == r) {
        hue = fmodf((g - b) / chroma, 6.0f);
    } else if (max == g) {
        hue = (b - r) / chroma + 2.0f;
    } else {
        hue = (r - g) / chroma + 4.0f;
    }
    return fmodf(hue * 60.0f + 360.0f, 360.0f);
}

[[nodiscard]] static Gfx* IvanMaterialDL(size_t step) {
    static std::array<IvanMaterial, HUE_STEPS> sMaterials;
    IvanMaterial& material = sMaterials[step];
    if (!material.instructions.empty()) {
        return material.instructions.data();
    }

    auto* resourceManager = Ship::Context::GetRawInstance()->GetResourceManager().get();
    const auto source =
        std::static_pointer_cast<Fast::DisplayList>(resourceManager->LoadResource(PLAYABLE_SAMUS_IVAN_MATERIAL_PATH));
    const auto texture =
        std::static_pointer_cast<Fast::Texture>(resourceManager->LoadResource(PLAYABLE_SAMUS_IVAN_TEXTURE_PATH));
    if ((source == nullptr) || (texture == nullptr) || (texture->Type != Fast::TextureType::RGBA32bpp)) {
        return nullptr;
    }

    const f32 degrees = static_cast<f32>(step) * HUE_STEP;
    material.texture.assign(texture->ImageData, texture->ImageData + texture->ImageDataSize);
    for (size_t i = 0; (i + 3) < material.texture.size(); i += 4) {
        RotateHue(material.texture[i], material.texture[i + 1], material.texture[i + 2], degrees);
    }

    material.instructions = source->Instructions;
    for (Gfx& command : material.instructions) {
        const u8 opcode = static_cast<u8>(command.words.w0 >> 24);
        if (opcode == G_SETTIMG_OTR_FILEPATH) {
            command = gsDPSetTextureImage(G_IM_FMT_RGBA, G_IM_SIZ_32b, 1, material.texture.data());
        } else if (opcode == G_SETPRIMCOLOR) {
            u8 r = (command.words.w1 >> 24) & 0xFF;
            u8 g = (command.words.w1 >> 16) & 0xFF;
            u8 b = (command.words.w1 >> 8) & 0xFF;
            RotateHue(r, g, b, degrees);
            command.words.w1 = (static_cast<u32>(r) << 24) | (static_cast<u32>(g) << 16) | (static_cast<u32>(b) << 8) |
                               (command.words.w1 & 0xFF);
        }
    }
    return material.instructions.data();
}

// The hue step that turns Ivan from Navi's idle glow to her current one.
[[nodiscard]] static size_t HueStep(const EnElf& navi) {
    const Color_RGBAf& glow = navi.outerColor;
    if (std::max({ glow.r, glow.g, glow.b }) - std::min({ glow.r, glow.g, glow.b }) < MIN_GLOW_CHROMA) {
        return 0;
    }
    const f32 turn = fmodf(Hue(glow.r, glow.g, glow.b) - IVAN_BASE_HUE + 360.0f, 360.0f);
    return static_cast<size_t>(lroundf(turn / HUE_STEP)) % HUE_STEPS;
}

// Ivan's display list without its material call, so the hue-turned material can be drawn first.
[[nodiscard]] static Gfx* IvanBodyDL() {
    static IvanBody sBody;
    if (sBody.instructions.empty()) {
        sBody.source = std::static_pointer_cast<Fast::DisplayList>(
            Ship::Context::GetRawInstance()->GetResourceManager()->LoadResource(PLAYABLE_SAMUS_IVAN_DL_PATH));
        if (sBody.source == nullptr) {
            return nullptr;
        }
        sBody.instructions = sBody.source->Instructions;
        for (size_t i = 0; i < sBody.instructions.size(); i++) {
            const u8 opcode = static_cast<u8>(sBody.instructions[i].words.w0 >> 24);
            if (opcode == G_DL_OTR_FILEPATH) {
                sBody.instructions[i] = gsDPNoOp();
            } else if ((opcode == G_DL_OTR_HASH) && ((i + 1) < sBody.instructions.size())) {
                sBody.instructions[i] = gsDPNoOp();
                sBody.instructions[++i] = gsDPNoOp();
            }
        }
    }
    return sBody.instructions.data();
}

static void DrawIvan(void* actorPtr, bool* result) {
    Actor& actor = *static_cast<Actor*>(actorPtr);
    if ((actor.params != FAIRY_NAVI) || !*result || (gPlayState == nullptr) ||
        (ResourceMgr_FileExists("__OTR__" PLAYABLE_SAMUS_IVAN_DL_PATH) == 0) ||
        (ResourceMgr_FileExists("__OTR__" PLAYABLE_SAMUS_IVAN_MATERIAL_PATH) == 0) ||
        (ResourceMgr_FileExists("__OTR__" PLAYABLE_SAMUS_IVAN_TEXTURE_PATH) == 0)) {
        return;
    }
    *result = false;

    PlayState* play = gPlayState;
    const EnElf& navi = *reinterpret_cast<EnElf*>(&actor);
    if (!NaviIsShown(navi, play)) {
        return;
    }
    Gfx* material = IvanMaterialDL(HueStep(navi));
    Gfx* body = IvanBodyDL();
    if ((material == nullptr) || (body == nullptr)) {
        return;
    }

    OPEN_DISPS(play->state.gfxCtx);

    Gfx_SetupDL_25Opa(play->state.gfxCtx);
    // Aims the reflection (texture gen) from the camera at Ivan; otherwise it keeps the last object's and smears.
    POLY_OPA_DISP = SamusReflection_Aim(play, POLY_OPA_DISP, actor.world.pos);
    const f32 scale = actor.scale.x * IVAN_SCALE_FACTOR;
    Matrix_Translate(actor.world.pos.x, actor.world.pos.y, actor.world.pos.z, MTXMODE_NEW);
    Matrix_RotateY(static_cast<f32>(BINANG_TO_RAD(actor.shape.rot.y)), MTXMODE_APPLY);
    Matrix_Scale(scale, scale, scale, MTXMODE_APPLY);
    gSPMatrix(POLY_OPA_DISP++, MATRIX_NEWMTX(play->state.gfxCtx), G_MTX_NOPUSH | G_MTX_LOAD | G_MTX_MODELVIEW);
    gSPDisplayList(POLY_OPA_DISP++, material);
    gSPDisplayList(POLY_OPA_DISP++, body);

    CLOSE_DISPS(play->state.gfxCtx);
}

[[nodiscard]] static bool IsLetter(char c) {
    return ((c >= 'a') && (c <= 'z')) || ((c >= 'A') && (c <= 'Z'));
}

// English text calls Navi Ivan; both names are four letters, so lines keep their layout.
static void RenameNavi(uint16_t textId) {
    if ((gSaveContext.language != LANGUAGE_ENG) || (gPlayState == nullptr)) {
        return;
    }
    MessageContext& msgCtx = gPlayState->msgCtx;
    char* text = msgCtx.font.msgBuf;
    const size_t length = msgCtx.font.msgLength;
    for (size_t i = 0; (i + 4) <= length; i++) {
        const bool wordStart = (i == 0) || !IsLetter(text[i - 1]);
        const bool wordEnd = ((i + 4) == length) || !IsLetter(text[i + 4]);
        if (wordStart && wordEnd && (memcmp(text + i, "Navi", 4) == 0)) {
            memcpy(text + i, "Ivan", 4);
        }
    }
}

static void RegisterSamusIvan() {
    const bool ivan = CVAR_PLAYABLE_SAMUS_VALUE && CVAR_PLAYABLE_SAMUS_IVAN_VALUE;
    COND_ID_HOOK(ShouldActorDraw, ACTOR_EN_ELF, ivan, DrawIvan);
    COND_HOOK(OnTextLoaded, ivan, RenameNavi);
}

static RegisterShipInitFunc initFunc(RegisterSamusIvan, { CVAR_PLAYABLE_SAMUS_NAME, CVAR_PLAYABLE_SAMUS_IVAN_NAME });
